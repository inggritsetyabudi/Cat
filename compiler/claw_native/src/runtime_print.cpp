#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>

#include <cstdint>
#include <string>
#include <vector>

namespace claw::native::runtime::detail {
namespace {

struct PrintKind {
    const char* suffix;
    llvm::Type* type;
    const char* format; // nullptr: handled specially below
    bool signExtend;    // widen to i32 signed before fprintf
    bool zeroExtend;    // widen to i32 unsigned before fprintf
};

void definePrint(RuntimeIr& rt, const PrintKind& kind, bool newline) {
    const std::string name = std::string("claw.runtime.") +
                             (newline ? "println." : "print.") + kind.suffix;
    auto* fn = rt.defineRuntime(name.c_str(), rt.voidTy, {kind.type});
    auto* arg = fn->getArg(0);
    if (kind.signExtend) arg->addAttr(llvm::Attribute::SExt);
    if (kind.zeroExtend) arg->addAttr(llvm::Attribute::ZExt);
    auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
    rt.builder.SetInsertPoint(entry);
    const std::string suffix = kind.suffix;
    if (suffix == "i1") {
        auto* text = rt.builder.CreateSelect(arg, rt.cstr("true"), rt.cstr("false"));
        rt.builder.CreateCall(rt.fputsFn, {text, rt.loadStdout()});
        rt.builder.CreateCall(rt.finishPrintFn,
                              {llvm::ConstantInt::get(rt.i1Ty, newline ? 1 : 0)});
    } else if (suffix == "i128") {
        rt.builder.CreateCall(rt.writeI128Fn, {arg});
        rt.builder.CreateCall(rt.finishPrintFn,
                              {llvm::ConstantInt::get(rt.i1Ty, newline ? 1 : 0)});
    } else if (suffix == "u128") {
        rt.builder.CreateCall(rt.writeU128Fn, {arg});
        rt.builder.CreateCall(rt.finishPrintFn,
                              {llvm::ConstantInt::get(rt.i1Ty, newline ? 1 : 0)});
    } else if (suffix == "slice" || suffix == "buffer") {
        auto* write = llvm::BasicBlock::Create(rt.context, "write", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(arg, llvm::ConstantPointerNull::get(rt.ptrTy)),
            write, done);
        rt.builder.SetInsertPoint(write);
        auto* structTy = suffix == "slice" ? rt.sliceTy : rt.bufferTy;
        auto* data = rt.builder.CreateLoad(
            rt.ptrTy, rt.builder.CreateStructGEP(structTy, arg, 0));
        auto* len = rt.builder.CreateLoad(
            rt.i64Ty, rt.builder.CreateStructGEP(structTy, arg, 1));
        rt.builder.CreateCall(rt.writeBytesFn, {data, len});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateCall(rt.finishPrintFn,
                              {llvm::ConstantInt::get(rt.i1Ty, newline ? 1 : 0)});
    } else {
        llvm::Value* value = arg;
        if (kind.signExtend) value = rt.builder.CreateSExt(arg, rt.i32Ty);
        if (kind.zeroExtend) value = rt.builder.CreateZExt(arg, rt.i32Ty);
        if (suffix == "float") value = rt.builder.CreateFPExt(arg, rt.doubleTy);
        std::string format = kind.format;
        if (newline) format += "\n";
        rt.builder.CreateCall(rt.fprintfFn, {rt.loadStdout(), rt.cstr(format), value});
        rt.builder.CreateCall(rt.fflushFn, {rt.loadStdout()});
    }
    rt.builder.CreateRetVoid();
}

// One format table for print and Show: an f-string interpolation
// renders a value exactly as print/println would (Bool true/false,
// decimal integers, %.9g/%.17g floats), so the two surfaces cannot
// drift. Char prints as its codepoint; its Show text is the scalar itself,
// UTF-8 encoded (see defineShow).
std::vector<PrintKind> printKinds(RuntimeIr& rt) {
    return {
        {"i1", rt.i1Ty, nullptr, false, false},
        {"i8", rt.i8Ty, "%d", true, false},
        {"u8", rt.i8Ty, "%u", false, true},
        {"i16", rt.i16Ty, "%d", true, false},
        {"u16", rt.i16Ty, "%u", false, true},
        {"i32", rt.i32Ty, "%d", false, false},
        {"u32", rt.i32Ty, "%u", false, false},
        {"i64", rt.i64Ty, "%lld", false, false},
        {"u64", rt.i64Ty, "%llu", false, false},
        {"usize", rt.i64Ty, "%llu", false, false},
        {"i128", rt.i128Ty, nullptr, false, false},
        {"u128", rt.i128Ty, nullptr, false, false},
        {"float", rt.floatTy, "%.9g", false, false},
        {"double", rt.doubleTy, "%.17g", false, false},
        {"ptr", rt.ptrTy, "%p", false, false},
        {"slice", rt.ptrTy, nullptr, false, false},
        {"buffer", rt.ptrTy, nullptr, false, false},
    };
}

// claw.runtime.show.<kind>(value, buffer) -> length. The caller
// passes a 64-byte buffer, enough for every kind here (the widest
// is a 128-bit integer at 40 digits plus sign). Str/String need no
// helper: their bytes are already the Show text.
void defineShow(RuntimeIr& rt, const PrintKind& kind) {
    const std::string suffix = kind.suffix;
    auto* fn = rt.defineRuntime(
        ("claw.runtime.show." + suffix).c_str(), rt.i64Ty, {kind.type, rt.ptrTy});
    auto* arg = fn->getArg(0);
    auto* buffer = fn->getArg(1);
    if (kind.signExtend) arg->addAttr(llvm::Attribute::SExt);
    if (kind.zeroExtend) arg->addAttr(llvm::Attribute::ZExt);
    rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
    const auto i64 = [&](std::int64_t value) {
        return llvm::ConstantInt::get(rt.i64Ty, static_cast<std::uint64_t>(value));
    };
    if (suffix == "i1") {
        auto* text = rt.builder.CreateSelect(arg, rt.cstr("true"), rt.cstr("false"));
        auto* length = rt.builder.CreateSelect(arg, i64(4), i64(5));
        rt.builder.CreateCall(rt.memcpyFn, {buffer, text, length});
        rt.builder.CreateRet(length);
        return;
    }
    if (suffix == "char") {
        // UTF-8 encode the Unicode scalar (sema/Char.from guarantee
        // a scalar, so no surrogate or out-of-range case reaches here).
        auto* one = llvm::BasicBlock::Create(rt.context, "one", fn);
        auto* two = llvm::BasicBlock::Create(rt.context, "two", fn);
        auto* three = llvm::BasicBlock::Create(rt.context, "three", fn);
        auto* four = llvm::BasicBlock::Create(rt.context, "four", fn);
        const auto storeByte = [&](int index, llvm::Value* value) {
            auto* at = rt.builder.CreateInBoundsGEP(
                rt.i8Ty, buffer, {i64(index)});
            rt.builder.CreateStore(rt.builder.CreateTrunc(value, rt.i8Ty), at);
        };
        const auto cont = [&](int shift) {
            return rt.builder.CreateOr(
                llvm::ConstantInt::get(rt.i32Ty, 0x80),
                rt.builder.CreateAnd(
                    rt.builder.CreateLShr(
                        arg, llvm::ConstantInt::get(rt.i32Ty, shift)),
                    llvm::ConstantInt::get(rt.i32Ty, 0x3F)));
        };
        const auto lead = [&](int bits, int shift) {
            return rt.builder.CreateOr(
                llvm::ConstantInt::get(rt.i32Ty, bits),
                rt.builder.CreateLShr(
                    arg, llvm::ConstantInt::get(rt.i32Ty, shift)));
        };
        auto* checkTwo = llvm::BasicBlock::Create(rt.context, "check.two", fn);
        auto* checkThree = llvm::BasicBlock::Create(rt.context, "check.three", fn);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpULT(arg, llvm::ConstantInt::get(rt.i32Ty, 0x80)),
            one, checkTwo);
        rt.builder.SetInsertPoint(checkTwo);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpULT(arg, llvm::ConstantInt::get(rt.i32Ty, 0x800)),
            two, checkThree);
        rt.builder.SetInsertPoint(checkThree);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpULT(arg, llvm::ConstantInt::get(rt.i32Ty, 0x10000)),
            three, four);
        rt.builder.SetInsertPoint(one);
        storeByte(0, arg);
        rt.builder.CreateRet(i64(1));
        rt.builder.SetInsertPoint(two);
        storeByte(0, lead(0xC0, 6));
        storeByte(1, cont(0));
        rt.builder.CreateRet(i64(2));
        rt.builder.SetInsertPoint(three);
        storeByte(0, lead(0xE0, 12));
        storeByte(1, cont(6));
        storeByte(2, cont(0));
        rt.builder.CreateRet(i64(3));
        rt.builder.SetInsertPoint(four);
        storeByte(0, lead(0xF0, 18));
        storeByte(1, cont(12));
        storeByte(2, cont(6));
        storeByte(3, cont(0));
        rt.builder.CreateRet(i64(4));
        return;
    }
    if (suffix == "i128" || suffix == "u128") {
        // Decimal digits, most significant first, mirroring the
        // write_i128/write_u128 print path (MIN magnitude included).
        auto* digits = rt.builder.CreateAlloca(
            llvm::ArrayType::get(rt.i8Ty, 48), nullptr, "digits");
        auto* count = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "count");
        auto* value = rt.builder.CreateAlloca(rt.i128Ty, nullptr, "value");
        auto* negative = rt.builder.CreateAlloca(rt.i1Ty, nullptr, "negative");
        rt.builder.CreateStore(i64(0), count);
        const bool isSigned = suffix == "i128";
        auto* isNegative = isSigned
            ? rt.builder.CreateICmpSLT(arg, llvm::ConstantInt::get(rt.i128Ty, 0))
            : llvm::ConstantInt::get(rt.i1Ty, 0);
        rt.builder.CreateStore(isNegative, negative);
        llvm::Value* magnitude = arg;
        if (isSigned) {
            magnitude = rt.builder.CreateSelect(
                isNegative,
                rt.builder.CreateAdd(
                    rt.builder.CreateNeg(rt.builder.CreateAdd(
                        arg, llvm::ConstantInt::get(rt.i128Ty, 1))),
                    llvm::ConstantInt::get(rt.i128Ty, 1)),
                arg);
        }
        rt.builder.CreateStore(magnitude, value);
        auto* zero = llvm::BasicBlock::Create(rt.context, "zero", fn);
        auto* digitLoop = llvm::BasicBlock::Create(rt.context, "digits.loop", fn);
        auto* emit = llvm::BasicBlock::Create(rt.context, "emit", fn);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(magnitude, llvm::ConstantInt::get(rt.i128Ty, 0)),
            zero, digitLoop);
        rt.builder.SetInsertPoint(zero);
        rt.builder.CreateStore(
            llvm::ConstantInt::get(rt.i8Ty, '0'),
            rt.builder.CreateInBoundsGEP(
                llvm::ArrayType::get(rt.i8Ty, 48), digits, {i64(0), i64(0)}));
        rt.builder.CreateStore(i64(1), count);
        rt.builder.CreateBr(emit);
        rt.builder.SetInsertPoint(digitLoop);
        auto* current = rt.builder.CreateLoad(rt.i128Ty, value);
        auto* digit = rt.builder.CreateURem(current, llvm::ConstantInt::get(rt.i128Ty, 10));
        auto* index = rt.builder.CreateLoad(rt.i64Ty, count);
        rt.builder.CreateStore(
            rt.builder.CreateAdd(
                rt.builder.CreateTrunc(digit, rt.i8Ty),
                llvm::ConstantInt::get(rt.i8Ty, '0')),
            rt.builder.CreateInBoundsGEP(
                llvm::ArrayType::get(rt.i8Ty, 48), digits, {i64(0), index}));
        rt.builder.CreateStore(rt.builder.CreateAdd(index, i64(1)), count);
        auto* next = rt.builder.CreateUDiv(current, llvm::ConstantInt::get(rt.i128Ty, 10));
        rt.builder.CreateStore(next, value);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(next, llvm::ConstantInt::get(rt.i128Ty, 0)),
            digitLoop, emit);
        rt.builder.SetInsertPoint(emit);
        // Copy out in reading order, sign first when negative.
        auto* total = rt.builder.CreateLoad(rt.i64Ty, count);
        auto* signLength = rt.builder.CreateSelect(
            rt.builder.CreateLoad(rt.i1Ty, negative), i64(1), i64(0));
        auto* signBlock = llvm::BasicBlock::Create(rt.context, "sign", fn);
        auto* copyInit = llvm::BasicBlock::Create(rt.context, "copy.init", fn);
        rt.builder.CreateCondBr(
            rt.builder.CreateLoad(rt.i1Ty, negative), signBlock, copyInit);
        rt.builder.SetInsertPoint(signBlock);
        rt.builder.CreateStore(
            llvm::ConstantInt::get(rt.i8Ty, '-'),
            rt.builder.CreateInBoundsGEP(rt.i8Ty, buffer, {i64(0)}));
        rt.builder.CreateBr(copyInit);
        rt.builder.SetInsertPoint(copyInit);
        auto* cursor = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "cursor");
        rt.builder.CreateStore(i64(0), cursor);
        auto* copy = llvm::BasicBlock::Create(rt.context, "copy", fn);
        auto* copyOne = llvm::BasicBlock::Create(rt.context, "copy.one", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.CreateBr(copy);
        rt.builder.SetInsertPoint(copy);
        auto* at = rt.builder.CreateLoad(rt.i64Ty, cursor);
        rt.builder.CreateCondBr(rt.builder.CreateICmpULT(at, total), copyOne, done);
        rt.builder.SetInsertPoint(copyOne);
        auto* sourceIndex = rt.builder.CreateSub(
            rt.builder.CreateSub(total, i64(1)), at);
        auto* ch = rt.builder.CreateLoad(
            rt.i8Ty,
            rt.builder.CreateInBoundsGEP(
                llvm::ArrayType::get(rt.i8Ty, 48), digits, {i64(0), sourceIndex}));
        rt.builder.CreateStore(
            ch,
            rt.builder.CreateInBoundsGEP(
                rt.i8Ty, buffer, {rt.builder.CreateAdd(signLength, at)}));
        rt.builder.CreateStore(rt.builder.CreateAdd(at, i64(1)), cursor);
        rt.builder.CreateBr(copy);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRet(rt.builder.CreateAdd(signLength, total));
        return;
    }
    llvm::Value* value = arg;
    if (kind.signExtend) value = rt.builder.CreateSExt(arg, rt.i32Ty);
    if (kind.zeroExtend) value = rt.builder.CreateZExt(arg, rt.i32Ty);
    if (suffix == "float") value = rt.builder.CreateFPExt(arg, rt.doubleTy);
    auto* written = rt.builder.CreateCall(
        rt.snprintfFn, {buffer, i64(64), rt.cstr(kind.format), value});
    rt.builder.CreateRet(rt.builder.CreateSExt(written, rt.i64Ty));
}

} // namespace

void addPrintDefinitions(RuntimeIr& rt) {
    for (const auto& kind : printKinds(rt)) {
        definePrint(rt, kind, false);
        definePrint(rt, kind, true);
    }
}

void addShowDefinitions(RuntimeIr& rt) {
    for (const auto& kind : printKinds(rt)) {
        const std::string suffix = kind.suffix;
        if (suffix == "ptr" || suffix == "slice" || suffix == "buffer") {
            continue;
        }
        defineShow(rt, kind);
    }
    defineShow(rt, {"char", rt.i32Ty, nullptr, false, false});
}

} // namespace claw::native::runtime::detail
