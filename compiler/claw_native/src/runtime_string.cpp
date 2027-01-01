#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>

namespace claw::native::runtime::detail {
namespace {

llvm::Constant* i64(RuntimeIr& rt, std::int64_t value) {
    return llvm::ConstantInt::get(rt.i64Ty, static_cast<std::uint64_t>(value));
}

llvm::Value* nullPtr(RuntimeIr& rt) {
    return llvm::ConstantPointerNull::get(rt.ptrTy);
}

llvm::Value* sliceData(RuntimeIr& rt, llvm::Value* slice) {
    return rt.builder.CreateLoad(rt.ptrTy, rt.builder.CreateStructGEP(rt.sliceTy, slice, 0));
}

llvm::Value* sliceLen(RuntimeIr& rt, llvm::Value* slice) {
    return rt.builder.CreateLoad(rt.i64Ty, rt.builder.CreateStructGEP(rt.sliceTy, slice, 1));
}

void retBool(RuntimeIr& rt, bool value) {
    rt.builder.CreateRet(llvm::ConstantInt::get(rt.i1Ty, value ? 1 : 0));
}

// Validates both slices (non-null, len >= 0, data non-null when len > 0)
// and branches to `valid` with data/len values stored in the slots, or
// returns false. Slots must be allocas created by the caller.
void branchIfValid(RuntimeIr& rt, llvm::Function* fn, llvm::Value* a, llvm::Value* b,
                   llvm::Value* aData, llvm::Value* aLen,
                   llvm::Value* bData, llvm::Value* bLen,
                   llvm::BasicBlock* valid) {
    auto* checkA = llvm::BasicBlock::Create(rt.context, "check.a", fn);
    auto* checkB = llvm::BasicBlock::Create(rt.context, "check.b", fn);
    auto* invalid = llvm::BasicBlock::Create(rt.context, "invalid", fn);
    auto* nonNull = rt.builder.CreateAnd(rt.builder.CreateICmpNE(a, nullPtr(rt)),
                                         rt.builder.CreateICmpNE(b, nullPtr(rt)));
    rt.builder.CreateCondBr(nonNull, checkA, invalid);
    rt.builder.SetInsertPoint(checkA);
    rt.builder.CreateStore(sliceData(rt, a), aData);
    rt.builder.CreateStore(sliceLen(rt, a), aLen);
    auto* aOk = rt.builder.CreateAnd(
        rt.builder.CreateICmpSGE(rt.builder.CreateLoad(rt.i64Ty, aLen), i64(rt, 0)),
        rt.builder.CreateOr(
            rt.builder.CreateICmpEQ(rt.builder.CreateLoad(rt.i64Ty, aLen), i64(rt, 0)),
            rt.builder.CreateICmpNE(rt.builder.CreateLoad(rt.ptrTy, aData), nullPtr(rt))));
    rt.builder.CreateCondBr(aOk, checkB, invalid);
    rt.builder.SetInsertPoint(checkB);
    rt.builder.CreateStore(sliceData(rt, b), bData);
    rt.builder.CreateStore(sliceLen(rt, b), bLen);
    auto* bOk = rt.builder.CreateAnd(
        rt.builder.CreateICmpSGE(rt.builder.CreateLoad(rt.i64Ty, bLen), i64(rt, 0)),
        rt.builder.CreateOr(
            rt.builder.CreateICmpEQ(rt.builder.CreateLoad(rt.i64Ty, bLen), i64(rt, 0)),
            rt.builder.CreateICmpNE(rt.builder.CreateLoad(rt.ptrTy, bData), nullPtr(rt))));
    rt.builder.CreateCondBr(bOk, valid, invalid);
    rt.builder.SetInsertPoint(invalid);
    retBool(rt, false);
}

struct Slots {
    llvm::Value* aData;
    llvm::Value* aLen;
    llvm::Value* bData;
    llvm::Value* bLen;
};

Slots makeSlots(RuntimeIr& rt) {
    return {rt.builder.CreateAlloca(rt.ptrTy, nullptr, "a.data"),
            rt.builder.CreateAlloca(rt.i64Ty, nullptr, "a.len"),
            rt.builder.CreateAlloca(rt.ptrTy, nullptr, "b.data"),
            rt.builder.CreateAlloca(rt.i64Ty, nullptr, "b.len")};
}

llvm::Function* defineSearch(RuntimeIr& rt, const char* name) {
    auto* fn = rt.defineRuntime(name, rt.i1Ty, {rt.ptrTy, rt.ptrTy});
    fn->getArg(0)->addAttr(llvm::Attribute::NoUndef);
    fn->getArg(1)->addAttr(llvm::Attribute::NoUndef);
    fn->addRetAttr(llvm::Attribute::ZExt);
    rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
    return fn;
}

} // namespace

void addStringDefinitions(RuntimeIr& rt) {
    { // str.scalar_len(data, byte_len): the character count
      // behind `Str.chars_count()`/`String.chars_count()`,
      // the number of Unicode scalar values. A Str/String is
      // valid UTF-8 by construction, so the scalar count is
      // exactly the non-continuation bytes ((b & 0xC0) != 0x80);
      // no validation and no grapheme clustering (a combining
      // mark counts as its own scalar). An empty text
      // (byte_len 0, data may be null) counts 0 without
      // touching the pointer. `len()` never calls this: it
      // reads the header byte count in O(1).
        auto* fn = rt.defineRuntime("claw.runtime.str.scalar_len",
                                    rt.i64Ty, {rt.ptrTy, rt.i64Ty});
        fn->getArg(0)->addAttr(llvm::Attribute::NoUndef);
        fn->getArg(1)->addAttr(llvm::Attribute::NoUndef);
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* indexSlot = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "index");
        auto* countSlot = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "count");
        rt.builder.CreateStore(i64(rt, 0), indexSlot);
        rt.builder.CreateStore(i64(rt, 0), countSlot);
        auto* scan = llvm::BasicBlock::Create(rt.context, "scan", fn);
        auto* body = llvm::BasicBlock::Create(rt.context, "body", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.CreateBr(scan);
        rt.builder.SetInsertPoint(scan);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(
                rt.builder.CreateLoad(rt.i64Ty, indexSlot), fn->getArg(1)),
            body, done);
        rt.builder.SetInsertPoint(body);
        auto* index = rt.builder.CreateLoad(rt.i64Ty, indexSlot);
        auto* byte = rt.builder.CreateLoad(
            rt.i8Ty,
            rt.builder.CreateInBoundsGEP(rt.i8Ty, fn->getArg(0), {index}));
        auto* isLead = rt.builder.CreateICmpNE(
            rt.builder.CreateAnd(byte, llvm::ConstantInt::get(rt.i8Ty, 0xC0)),
            llvm::ConstantInt::get(rt.i8Ty, 0x80));
        rt.builder.CreateStore(
            rt.builder.CreateAdd(
                rt.builder.CreateLoad(rt.i64Ty, countSlot),
                rt.builder.CreateZExt(isLead, rt.i64Ty)),
            countSlot);
        rt.builder.CreateStore(
            rt.builder.CreateAdd(index, i64(rt, 1)), indexSlot);
        rt.builder.CreateBr(scan);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRet(rt.builder.CreateLoad(rt.i64Ty, countSlot));
    }
    { // str.eq(a, b): identity, then length, then memcmp. Invalid slices
      // (negative len, null data with len > 0) compare unequal instead of
      // reaching memcmp with a wrapped size as the C runtime could.
        auto* fn = defineSearch(rt, "claw.runtime.str.eq");
        auto slots = makeSlots(rt);
        auto* same = llvm::BasicBlock::Create(rt.context, "same", fn);
        auto* check = llvm::BasicBlock::Create(rt.context, "check", fn);
        auto* valid = llvm::BasicBlock::Create(rt.context, "valid", fn);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(fn->getArg(0), fn->getArg(1)), same, check);
        rt.builder.SetInsertPoint(same);
        retBool(rt, true);
        rt.builder.SetInsertPoint(check);
        branchIfValid(rt, fn, fn->getArg(0), fn->getArg(1),
                      slots.aData, slots.aLen, slots.bData, slots.bLen, valid);
        rt.builder.SetInsertPoint(valid);
        auto* lenA = rt.builder.CreateLoad(rt.i64Ty, slots.aLen);
        auto* lenB = rt.builder.CreateLoad(rt.i64Ty, slots.bLen);
        auto* compare = llvm::BasicBlock::Create(rt.context, "compare", fn);
        auto* unequal = llvm::BasicBlock::Create(rt.context, "unequal", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpEQ(lenA, lenB), compare, unequal);
        rt.builder.SetInsertPoint(unequal);
        retBool(rt, false);
        rt.builder.SetInsertPoint(compare);
        auto* empty = llvm::BasicBlock::Create(rt.context, "empty", fn);
        auto* memcmpBlock = llvm::BasicBlock::Create(rt.context, "memcmp", fn);
        auto* trivial = rt.builder.CreateOr(
            rt.builder.CreateICmpEQ(lenA, i64(rt, 0)),
            rt.builder.CreateICmpEQ(rt.builder.CreateLoad(rt.ptrTy, slots.aData),
                                    rt.builder.CreateLoad(rt.ptrTy, slots.bData)));
        rt.builder.CreateCondBr(trivial, empty, memcmpBlock);
        rt.builder.SetInsertPoint(empty);
        retBool(rt, true);
        rt.builder.SetInsertPoint(memcmpBlock);
        auto* cmp = rt.builder.CreateCall(
            rt.memcmpFn, {rt.builder.CreateLoad(rt.ptrTy, slots.aData),
                          rt.builder.CreateLoad(rt.ptrTy, slots.bData), lenA});
        rt.builder.CreateRet(rt.builder.CreateICmpEQ(cmp, llvm::ConstantInt::get(rt.i32Ty, 0)));
    }
    { // str.starts_with(text, prefix)
        auto* fn = defineSearch(rt, "claw.runtime.str.starts_with");
        auto slots = makeSlots(rt);
        auto* valid = llvm::BasicBlock::Create(rt.context, "valid", fn);
        branchIfValid(rt, fn, fn->getArg(0), fn->getArg(1),
                      slots.aData, slots.aLen, slots.bData, slots.bLen, valid);
        rt.builder.SetInsertPoint(valid);
        auto* textLen = rt.builder.CreateLoad(rt.i64Ty, slots.aLen);
        auto* prefixLen = rt.builder.CreateLoad(rt.i64Ty, slots.bLen);
        auto* compare = llvm::BasicBlock::Create(rt.context, "compare", fn);
        auto* tooLong = llvm::BasicBlock::Create(rt.context, "too.long", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpSLE(prefixLen, textLen), compare, tooLong);
        rt.builder.SetInsertPoint(tooLong);
        retBool(rt, false);
        rt.builder.SetInsertPoint(compare);
        auto* empty = llvm::BasicBlock::Create(rt.context, "empty", fn);
        auto* memcmpBlock = llvm::BasicBlock::Create(rt.context, "memcmp", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpEQ(prefixLen, i64(rt, 0)),
                                empty, memcmpBlock);
        rt.builder.SetInsertPoint(empty);
        retBool(rt, true);
        rt.builder.SetInsertPoint(memcmpBlock);
        auto* cmp = rt.builder.CreateCall(
            rt.memcmpFn, {rt.builder.CreateLoad(rt.ptrTy, slots.aData),
                          rt.builder.CreateLoad(rt.ptrTy, slots.bData), prefixLen});
        rt.builder.CreateRet(rt.builder.CreateICmpEQ(cmp, llvm::ConstantInt::get(rt.i32Ty, 0)));
    }
    { // str.ends_with(text, suffix)
        auto* fn = defineSearch(rt, "claw.runtime.str.ends_with");
        auto slots = makeSlots(rt);
        auto* valid = llvm::BasicBlock::Create(rt.context, "valid", fn);
        branchIfValid(rt, fn, fn->getArg(0), fn->getArg(1),
                      slots.aData, slots.aLen, slots.bData, slots.bLen, valid);
        rt.builder.SetInsertPoint(valid);
        auto* textLen = rt.builder.CreateLoad(rt.i64Ty, slots.aLen);
        auto* suffixLen = rt.builder.CreateLoad(rt.i64Ty, slots.bLen);
        auto* compare = llvm::BasicBlock::Create(rt.context, "compare", fn);
        auto* tooLong = llvm::BasicBlock::Create(rt.context, "too.long", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpSLE(suffixLen, textLen), compare, tooLong);
        rt.builder.SetInsertPoint(tooLong);
        retBool(rt, false);
        rt.builder.SetInsertPoint(compare);
        auto* empty = llvm::BasicBlock::Create(rt.context, "empty", fn);
        auto* memcmpBlock = llvm::BasicBlock::Create(rt.context, "memcmp", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpEQ(suffixLen, i64(rt, 0)),
                                empty, memcmpBlock);
        rt.builder.SetInsertPoint(empty);
        retBool(rt, true);
        rt.builder.SetInsertPoint(memcmpBlock);
        auto* offset = rt.builder.CreateSub(textLen, suffixLen);
        auto* tail = rt.builder.CreateInBoundsGEP(
            rt.i8Ty, rt.builder.CreateLoad(rt.ptrTy, slots.aData), {offset});
        auto* cmp = rt.builder.CreateCall(
            rt.memcmpFn, {tail, rt.builder.CreateLoad(rt.ptrTy, slots.bData), suffixLen});
        rt.builder.CreateRet(rt.builder.CreateICmpEQ(cmp, llvm::ConstantInt::get(rt.i32Ty, 0)));
    }
    { // str.contains(text, needle): byte-exact scan, empty needle matches.
        auto* fn = defineSearch(rt, "claw.runtime.str.contains");
        auto slots = makeSlots(rt);
        auto* valid = llvm::BasicBlock::Create(rt.context, "valid", fn);
        branchIfValid(rt, fn, fn->getArg(0), fn->getArg(1),
                      slots.aData, slots.aLen, slots.bData, slots.bLen, valid);
        rt.builder.SetInsertPoint(valid);
        auto* textLen = rt.builder.CreateLoad(rt.i64Ty, slots.aLen);
        auto* needleLen = rt.builder.CreateLoad(rt.i64Ty, slots.bLen);
        auto* empty = llvm::BasicBlock::Create(rt.context, "empty", fn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpEQ(needleLen, i64(rt, 0)), empty, sized);
        rt.builder.SetInsertPoint(empty);
        retBool(rt, true);
        rt.builder.SetInsertPoint(sized);
        auto* scanInit = llvm::BasicBlock::Create(rt.context, "scan.init", fn);
        auto* tooLong = llvm::BasicBlock::Create(rt.context, "too.long", fn);
        rt.builder.CreateCondBr(rt.builder.CreateICmpSLE(needleLen, textLen), scanInit, tooLong);
        rt.builder.SetInsertPoint(tooLong);
        retBool(rt, false);
        rt.builder.SetInsertPoint(scanInit);
        auto* startSlot = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "start");
        rt.builder.CreateStore(i64(rt, 0), startSlot);
        auto* scan = llvm::BasicBlock::Create(rt.context, "scan", fn);
        auto* probe = llvm::BasicBlock::Create(rt.context, "probe", fn);
        auto* found = llvm::BasicBlock::Create(rt.context, "found", fn);
        auto* advance = llvm::BasicBlock::Create(rt.context, "advance", fn);
        auto* absent = llvm::BasicBlock::Create(rt.context, "absent", fn);
        rt.builder.CreateBr(scan);
        rt.builder.SetInsertPoint(scan);
        auto* start = rt.builder.CreateLoad(rt.i64Ty, startSlot);
        auto* lastStart = rt.builder.CreateSub(
            rt.builder.CreateLoad(rt.i64Ty, slots.aLen),
            rt.builder.CreateLoad(rt.i64Ty, slots.bLen));
        rt.builder.CreateCondBr(rt.builder.CreateICmpSLE(start, lastStart), probe, absent);
        rt.builder.SetInsertPoint(probe);
        auto* at = rt.builder.CreateInBoundsGEP(
            rt.i8Ty, rt.builder.CreateLoad(rt.ptrTy, slots.aData), {start});
        auto* cmp = rt.builder.CreateCall(
            rt.memcmpFn, {at, rt.builder.CreateLoad(rt.ptrTy, slots.bData),
                          rt.builder.CreateLoad(rt.i64Ty, slots.bLen)});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(cmp, llvm::ConstantInt::get(rt.i32Ty, 0)), found, advance);
        rt.builder.SetInsertPoint(found);
        retBool(rt, true);
        rt.builder.SetInsertPoint(advance);
        rt.builder.CreateStore(rt.builder.CreateAdd(start, i64(rt, 1)), startSlot);
        rt.builder.CreateBr(scan);
        rt.builder.SetInsertPoint(absent);
        retBool(rt, false);
    }
}

} // namespace claw::native::runtime::detail
