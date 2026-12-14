#include "native/runtime/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>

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

} // namespace

void addPrintDefinitions(RuntimeIr& rt) {
    const std::vector<PrintKind> kinds = {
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
    for (const auto& kind : kinds) {
        definePrint(rt, kind, false);
        definePrint(rt, kind, true);
    }
}

} // namespace claw::native::runtime::detail
