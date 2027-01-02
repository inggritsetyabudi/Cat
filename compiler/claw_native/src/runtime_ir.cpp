#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Type.h>
#include <llvm/TargetParser/Triple.h>

namespace claw::native::runtime::detail {
namespace {

llvm::Function* makeFunction(llvm::Module& module, const char* name,
                             llvm::Type* result,
                             std::vector<llvm::Type*> params,
                             llvm::GlobalValue::LinkageTypes linkage,
                             bool variadic = false) {
    auto* type = llvm::FunctionType::get(result, params, variadic);
    return llvm::Function::Create(type, linkage, name, module);
}

} // namespace

RuntimeIr::RuntimeIr(llvm::Module& moduleRef)
    : module(moduleRef), context(moduleRef.getContext()), builder(context) {
    voidTy = llvm::Type::getVoidTy(context);
    i1Ty = llvm::Type::getInt1Ty(context);
    i8Ty = llvm::Type::getInt8Ty(context);
    i16Ty = llvm::Type::getInt16Ty(context);
    i32Ty = llvm::Type::getInt32Ty(context);
    i64Ty = llvm::Type::getInt64Ty(context);
    i128Ty = llvm::Type::getInt128Ty(context);
    floatTy = llvm::Type::getFloatTy(context);
    doubleTy = llvm::Type::getDoubleTy(context);
    ptrTy = llvm::PointerType::get(context, 0);
    sliceTy = llvm::StructType::create(context, {ptrTy, i64Ty}, "claw.slice");
    bufferTy = llvm::StructType::create(context, {ptrTy, i64Ty, i64Ty}, "claw.buffer");
    hashedBufferTy = llvm::StructType::create(
        context, {ptrTy, i64Ty, i64Ty, i64Ty, i64Ty}, "claw.hashed_buffer");
    queueBufferTy = llvm::StructType::create(
        context, {ptrTy, i64Ty, i64Ty, i64Ty}, "claw.queue_buffer");
    arenaTy = llvm::StructType::create(
        context, {ptrTy, i64Ty, i64Ty, i64Ty, i64Ty, i64Ty, i64Ty, i64Ty}, "claw.arena");

    mallocFn = declareLibc("malloc", ptrTy, {i64Ty});
    reallocFn = declareLibc("realloc", ptrTy, {ptrTy, i64Ty});
    freeFn = declareLibc("free", voidTy, {ptrTy});
    memcpyFn = declareLibc("memcpy", ptrTy, {ptrTy, ptrTy, i64Ty});
    memcmpFn = declareLibc("memcmp", i32Ty, {ptrTy, ptrTy, i64Ty});
    fwriteFn = declareLibc("fwrite", i64Ty, {ptrTy, i64Ty, i64Ty, ptrTy});
    fputcFn = declareLibc("fputc", i32Ty, {i32Ty, ptrTy});
    fputsFn = declareLibc("fputs", i32Ty, {ptrTy, ptrTy});
    fprintfFn = declareLibc("fprintf", i32Ty, {ptrTy, ptrTy}, true);
    snprintfFn = declareLibc("snprintf", i32Ty, {ptrTy, i64Ty, ptrTy}, true);
    fflushFn = declareLibc("fflush", i32Ty, {ptrTy});
    abortFn = declareLibc("abort", voidTy, {});
    abortFn->addFnAttr(llvm::Attribute::NoReturn);

    windows = module.getTargetTriple().isOSWindows();
    if (windows) {
        iobFn = declareLibc("__acrt_iob_func", ptrTy, {i32Ty});
    } else {
        stdoutVar = new llvm::GlobalVariable(
            module, ptrTy, false, llvm::GlobalValue::ExternalLinkage, nullptr, "stdout");
        stderrVar = new llvm::GlobalVariable(
            module, ptrTy, false, llvm::GlobalValue::ExternalLinkage, nullptr, "stderr");
    }

    // Private helpers first so family definitions can call them.
    writeBytesFn = defineInternal("claw.runtime.internal.write_bytes", voidTy, {ptrTy, i64Ty});
    writeU128Fn = defineInternal("claw.runtime.internal.write_u128", voidTy, {i128Ty});
    writeI128Fn = defineInternal("claw.runtime.internal.write_i128", voidTy, {i128Ty});
    finishPrintFn = defineInternal("claw.runtime.internal.finish_print", voidTy, {i1Ty});
    fatalFn = defineInternal("claw.runtime.internal.fatal", voidTy, {ptrTy});
    fatalFn->addFnAttr(llvm::Attribute::NoReturn);

    { // write_bytes(ptr, len): fwrite when non-null and len > 0.
        auto* entry = llvm::BasicBlock::Create(context, "entry", writeBytesFn);
        auto* write = llvm::BasicBlock::Create(context, "write", writeBytesFn);
        auto* done = llvm::BasicBlock::Create(context, "done", writeBytesFn);
        builder.SetInsertPoint(entry);
        auto* ptr = writeBytesFn->getArg(0);
        auto* len = writeBytesFn->getArg(1);
        auto* usable = builder.CreateAnd(
            builder.CreateICmpNE(ptr, llvm::ConstantPointerNull::get(ptrTy)),
            builder.CreateICmpSGT(len, llvm::ConstantInt::get(i64Ty, 0)));
        builder.CreateCondBr(usable, write, done);
        builder.SetInsertPoint(write);
        builder.CreateCall(fwriteFn, {ptr, llvm::ConstantInt::get(i64Ty, 1), len, loadStdout()});
        builder.CreateBr(done);
        builder.SetInsertPoint(done);
        builder.CreateRetVoid();
    }
    { // write_u128(magnitude): decimal digits via a 48-byte stack buffer.
        auto* entry = llvm::BasicBlock::Create(context, "entry", writeU128Fn);
        auto* zero = llvm::BasicBlock::Create(context, "zero", writeU128Fn);
        auto* digits = llvm::BasicBlock::Create(context, "digits", writeU128Fn);
        auto* emit = llvm::BasicBlock::Create(context, "emit", writeU128Fn);
        auto* done = llvm::BasicBlock::Create(context, "done", writeU128Fn);
        builder.SetInsertPoint(entry);
        auto* buffer = builder.CreateAlloca(llvm::ArrayType::get(i8Ty, 48), nullptr, "buffer");
        auto* count = builder.CreateAlloca(i64Ty, nullptr, "count");
        auto* value = builder.CreateAlloca(i128Ty, nullptr, "value");
        builder.CreateStore(llvm::ConstantInt::get(i64Ty, 0), count);
        builder.CreateStore(writeU128Fn->getArg(0), value);
        builder.CreateCondBr(
            builder.CreateICmpEQ(writeU128Fn->getArg(0), llvm::ConstantInt::get(i128Ty, 0)),
            zero, digits);
        builder.SetInsertPoint(zero);
        builder.CreateCall(fputcFn, {llvm::ConstantInt::get(i32Ty, '0'), loadStdout()});
        builder.CreateBr(done);
        builder.SetInsertPoint(digits);
        auto* current = builder.CreateLoad(i128Ty, value);
        auto* digit = builder.CreateURem(current, llvm::ConstantInt::get(i128Ty, 10));
        auto* ch = builder.CreateAdd(
            builder.CreateTrunc(digit, i8Ty), llvm::ConstantInt::get(i8Ty, '0'));
        auto* index = builder.CreateLoad(i64Ty, count);
        builder.CreateStore(
            ch, builder.CreateInBoundsGEP(llvm::ArrayType::get(i8Ty, 48), buffer,
                                          {llvm::ConstantInt::get(i64Ty, 0), index}));
        builder.CreateStore(builder.CreateAdd(index, llvm::ConstantInt::get(i64Ty, 1)), count);
        auto* next = builder.CreateUDiv(current, llvm::ConstantInt::get(i128Ty, 10));
        builder.CreateStore(next, value);
        builder.CreateCondBr(
            builder.CreateICmpNE(next, llvm::ConstantInt::get(i128Ty, 0)), digits, emit);
        builder.SetInsertPoint(emit);
        auto* remaining = builder.CreateLoad(i64Ty, count);
        auto* more = builder.CreateICmpSGT(remaining, llvm::ConstantInt::get(i64Ty, 0));
        auto* emitOne = llvm::BasicBlock::Create(context, "emit.one", writeU128Fn);
        builder.CreateCondBr(more, emitOne, done);
        builder.SetInsertPoint(emitOne);
        auto* decremented = builder.CreateSub(remaining, llvm::ConstantInt::get(i64Ty, 1));
        builder.CreateStore(decremented, count);
        auto* outCh = builder.CreateLoad(
            i8Ty, builder.CreateInBoundsGEP(llvm::ArrayType::get(i8Ty, 48), buffer,
                                            {llvm::ConstantInt::get(i64Ty, 0), decremented}));
        builder.CreateCall(
            fputcFn, {builder.CreateZExt(outCh, i32Ty), loadStdout()});
        builder.CreateBr(emit);
        builder.SetInsertPoint(done);
        builder.CreateRetVoid();
    }
    { // write_i128(value): sign, then magnitude without overflowing MIN.
        auto* entry = llvm::BasicBlock::Create(context, "entry", writeI128Fn);
        auto* negative = llvm::BasicBlock::Create(context, "negative", writeI128Fn);
        auto* positive = llvm::BasicBlock::Create(context, "positive", writeI128Fn);
        builder.SetInsertPoint(entry);
        auto* value = writeI128Fn->getArg(0);
        builder.CreateCondBr(
            builder.CreateICmpSLT(value, llvm::ConstantInt::get(i128Ty, 0)),
            negative, positive);
        builder.SetInsertPoint(negative);
        builder.CreateCall(fputcFn, {llvm::ConstantInt::get(i32Ty, '-'), loadStdout()});
        auto* magnitude = builder.CreateAdd(
            builder.CreateNeg(builder.CreateAdd(value, llvm::ConstantInt::get(i128Ty, 1))),
            llvm::ConstantInt::get(i128Ty, 1));
        builder.CreateCall(writeU128Fn, {magnitude});
        builder.CreateRetVoid();
        builder.SetInsertPoint(positive);
        builder.CreateCall(writeU128Fn, {value});
        builder.CreateRetVoid();
    }
    { // finish_print(newline): optional '\n', then fflush(stdout).
        auto* entry = llvm::BasicBlock::Create(context, "entry", finishPrintFn);
        auto* newline = llvm::BasicBlock::Create(context, "newline", finishPrintFn);
        auto* flush = llvm::BasicBlock::Create(context, "flush", finishPrintFn);
        builder.SetInsertPoint(entry);
        builder.CreateCondBr(finishPrintFn->getArg(0), newline, flush);
        builder.SetInsertPoint(newline);
        builder.CreateCall(fputcFn, {llvm::ConstantInt::get(i32Ty, '\n'), loadStdout()});
        builder.CreateBr(flush);
        builder.SetInsertPoint(flush);
        builder.CreateCall(fflushFn, {loadStdout()});
        builder.CreateRetVoid();
    }
    { // fatal(message): fputs(message, stderr); fflush(stderr);
      // abort(). On Windows UCRT abort() fast-fails with
      // 0xC0000409 instead of a plain exit code, so the fatal
      // path exits 134 (128+SIGABRT, the Linux form) through
      // ExitProcess for one exact contract on both targets.
        auto* entry = llvm::BasicBlock::Create(context, "entry", fatalFn);
        builder.SetInsertPoint(entry);
        builder.CreateCall(fputsFn, {fatalFn->getArg(0), loadStderr()});
        builder.CreateCall(fflushFn, {loadStderr()});
        emitAbort();
        builder.CreateUnreachable();
    }
}

llvm::Value* RuntimeIr::cstr(const std::string& text) {
    auto* constant = llvm::ConstantDataArray::getString(context, text, true);
    auto* global = new llvm::GlobalVariable(
        module, constant->getType(), true,
        llvm::GlobalValue::PrivateLinkage, constant, ".claw.runtime.str");
    global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    return global;
}

llvm::Value* RuntimeIr::loadStdout() {
    if (windows) {
        return builder.CreateCall(
            iobFn, {llvm::ConstantInt::get(i32Ty, 1)}, "stdout");
    }
    return builder.CreateLoad(ptrTy, stdoutVar, "stdout");
}

llvm::Value* RuntimeIr::loadStderr() {
    if (windows) {
        return builder.CreateCall(
            iobFn, {llvm::ConstantInt::get(i32Ty, 2)}, "stderr");
    }
    return builder.CreateLoad(ptrTy, stderrVar, "stderr");
}

llvm::Function* RuntimeIr::declareLibc(const char* name, llvm::Type* result,
                                       std::vector<llvm::Type*> params,
                                       bool variadic) {
    // Reuse an existing declaration of the same name: a second
    // Function::Create would be renamed by LLVM (ExitProcess.68
    // on Windows, where both the fatal path and the stack
    // guard declare ExitProcess) and fail the link.
    if (auto* existing = module.getFunction(name)) {
        return existing;
    }
    return makeFunction(module, name, result, params,
                        llvm::GlobalValue::ExternalLinkage, variadic);
}

llvm::Function* RuntimeIr::defineRuntime(const char* name, llvm::Type* result,
                                         std::vector<llvm::Type*> params) {
    return makeFunction(module, name, result, params,
                        llvm::GlobalValue::ExternalLinkage);
}

llvm::Function* RuntimeIr::defineInternal(const char* name, llvm::Type* result,
                                          std::vector<llvm::Type*> params) {
    auto* fn = makeFunction(module, name, result, params,
                            llvm::GlobalValue::PrivateLinkage);
    fn->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    return fn;
}

void RuntimeIr::emitAbort() {
    if (windows) {
        auto* exitProcessFn = declareLibc("ExitProcess", voidTy, {i32Ty});
        exitProcessFn->addFnAttr(llvm::Attribute::NoReturn);
        builder.CreateCall(exitProcessFn,
                           {llvm::ConstantInt::get(i32Ty, 134)});
    } else {
        builder.CreateCall(abortFn, {});
    }
}

void RuntimeIr::emitFatal(const std::string& message) {
    builder.CreateCall(fatalFn, {cstr(message)});
    builder.CreateUnreachable();
}

} // namespace claw::native::runtime::detail
