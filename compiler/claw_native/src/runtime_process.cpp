#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>

namespace claw::native::runtime::detail {
namespace {

llvm::Constant* i64(RuntimeIr& rt, std::int64_t value) {
    return llvm::ConstantInt::get(rt.i64Ty, static_cast<std::uint64_t>(value));
}

llvm::Value* nullPtr(RuntimeIr& rt) {
    return llvm::ConstantPointerNull::get(rt.ptrTy);
}

} // namespace

// Process boundary (i67): the native entry wrapper hands the C
// argc/argv pair to claw_process_capture before any user code,
// and std.process reads arguments and environment values back
// through copy-out helpers only. No pointer ever crosses into
// Cat: arg/env bytes are copied into a Cat-owned buffer whose
// real length travels with it (raw MutBytes), and the return is
// a scalar byte count. A foreign `raw CStr` return stays
// rejected, so getenv/argv cannot be laundered into Cat; these
// plain-named symbols are what the stdlib declares foreign,
// inside `raw { }`, exactly like libc `open`/`read` in std.fs.
//
// Copy contract for arg_copy/env_copy/current_dir_copy: returns the full byte
// length of the value (excluding the C terminator), copying
// min(capacity, length) bytes when the buffer is non-null and
// capacity > 0, or -1 when there is no such value (index out
// of range, environment name absent, or nothing captured).
// The caller sizes its buffer from a first call and retries
// if a later call reports a larger length, so a value that
// grows between calls (setenv through foreign code) is never
// silently truncated.
//
// Windows form: arguments are the wide command line
// (GetCommandLineW + CommandLineToArgvW), environment and
// current directory are the wide UCRT calls (_wgetenv,
// _wgetcwd), and every value converts to UTF-8 strictly on
// copy-out through the runtime_fs wide helpers, so a
// non-ASCII argument, environment value, or directory name
// is exact UTF-8 text in Cat instead of ANSI-codepage
// bytes. An unpaired surrogate in a value returns the
// invalid-UTF-8 sentinel -(1<<62), which std.process
// reports as invalid_utf8. Capture also switches fds
// 0/1/2 to _O_BINARY: Cat standard streams are bytes in
// both directions, never LF/CRLF translated.
void addProcessDefinitions(RuntimeIr& rt) {
    auto* argcVar = new llvm::GlobalVariable(
        rt.module, rt.i64Ty, false, llvm::GlobalValue::PrivateLinkage,
        i64(rt, -1), "claw.process.argc");
    auto* argvVar = new llvm::GlobalVariable(
        rt.module, rt.ptrTy, false, llvm::GlobalValue::PrivateLinkage,
        llvm::ConstantPointerNull::get(rt.ptrTy), "claw.process.argv");

    auto* strlenFn = rt.declareLibc("strlen", rt.i64Ty, {rt.ptrTy});
    auto* getenvFn =
        rt.windows ? nullptr
                   : rt.declareLibc("getenv", rt.ptrTy, {rt.ptrTy});
    auto* getcwdFn =
        rt.windows ? nullptr
                   : rt.declareLibc("getcwd", rt.ptrTy, {rt.ptrTy, rt.i64Ty});
    llvm::Function* wgetenvFn = nullptr;
    llvm::Function* wgetcwdFn = nullptr;
    llvm::Function* getCommandLineFn = nullptr;
    llvm::Function* commandLineToArgvFn = nullptr;
    if (rt.windows) {
        wgetenvFn = rt.declareLibc("_wgetenv", rt.ptrTy, {rt.ptrTy});
        wgetcwdFn = rt.declareLibc("_wgetcwd", rt.ptrTy, {rt.ptrTy, rt.i32Ty});
        getCommandLineFn = rt.declareLibc("GetCommandLineW", rt.ptrTy, {});
        commandLineToArgvFn = rt.declareLibc("CommandLineToArgvW", rt.ptrTy,
                                             {rt.ptrTy, rt.ptrTy});
    }
    auto* errnoLocationFn = rt.declareLibc(
        rt.windows ? "_errno" : "__errno_location", rt.ptrTy, {});
    auto* exitFn = rt.declareLibc("exit", rt.voidTy, {rt.i32Ty});

    // copy_out(src, buf, cap) -> i64: the shared copy contract.
    auto* copyOut = rt.defineInternal(
        "claw.runtime.internal.process_copy_out", rt.i64Ty,
        {rt.ptrTy, rt.ptrTy, rt.i64Ty, rt.i32Ty});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", copyOut);
        auto* measure = llvm::BasicBlock::Create(rt.context, "measure", copyOut);
        auto* copy = llvm::BasicBlock::Create(rt.context, "copy", copyOut);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", copyOut);
        auto* absent = llvm::BasicBlock::Create(rt.context, "absent", copyOut);
        rt.builder.SetInsertPoint(entry);
        auto* src = copyOut->getArg(0);
        auto* buf = copyOut->getArg(1);
        auto* cap = copyOut->getArg(2);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(src, nullPtr(rt)), absent, measure);
        rt.builder.SetInsertPoint(measure);
        auto* len = rt.builder.CreateCall(strlenFn, {src}, "len");
        auto* usable = rt.builder.CreateAnd(
            rt.builder.CreateICmpNE(buf, nullPtr(rt)),
            rt.builder.CreateAnd(
                rt.builder.CreateICmpSGT(cap, i64(rt, 0)),
                rt.builder.CreateICmpSGT(len, i64(rt, 0))));
        rt.builder.CreateCondBr(usable, copy, done);
        rt.builder.SetInsertPoint(copy);
        auto* fits = rt.builder.CreateICmpSLE(len, cap);
        auto* count = rt.builder.CreateSelect(fits, len, cap, "count");
        rt.builder.CreateCall(rt.memcpyFn, {buf, src, count});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRet(len);
        rt.builder.SetInsertPoint(absent);
        rt.builder.CreateRet(i64(rt, -1));
    }

    // claw_process_capture(argc, argv): called once by the
    // native entry wrapper before the stack guard's user code.
    // A negative argc or null argv records "unavailable" (-1).
    // Windows ignores the narrow pair: capture switches fds
    // 0/1/2 to _O_BINARY (Cat streams are bytes; UCRT text
    // mode would translate LF/CRLF and corrupt exact output
    // and input) and parses the wide command line, storing
    // the UTF-16 argv array for UTF-8 copy-out. A parse
    // failure records unavailable, never ANSI bytes.
    llvm::Function* setmodeFn = nullptr;
    llvm::Function* setInvalidParamFn = nullptr;
    llvm::Function* invalidParamHandler = nullptr;
    if (rt.windows) {
        setmodeFn = rt.declareLibc("_setmode", rt.i32Ty, {rt.i32Ty, rt.i32Ty});
        // UCRT validates descriptors and buffers and, by
        // default, fast-fails the process (0xC0000409) on an
        // invalid parameter -- reading a closed stdin would
        // crash instead of reporting read_failed(9) like
        // Linux. A no-op handler makes the UCRT calls
        // return -1 with errno EBADF/EINVAL, which is the
        // IoError contract.
        setInvalidParamFn = rt.declareLibc(
            "_set_invalid_parameter_handler", rt.ptrTy, {rt.ptrTy});
        invalidParamHandler = rt.defineInternal(
            "claw.runtime.internal.invalid_parameter_handler", rt.voidTy,
            {rt.ptrTy, rt.ptrTy, rt.ptrTy, rt.i32Ty, rt.i64Ty});
        auto* handlerEntry = llvm::BasicBlock::Create(
            rt.context, "entry", invalidParamHandler);
        rt.builder.SetInsertPoint(handlerEntry);
        rt.builder.CreateRetVoid();
    }
    auto* capture = rt.defineRuntime(
        "claw_process_capture", rt.voidTy, {rt.i32Ty, rt.ptrTy});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", capture);
        auto* unavailable =
            llvm::BasicBlock::Create(rt.context, "unavailable", capture);
        rt.builder.SetInsertPoint(entry);
        if (setmodeFn != nullptr) {
            rt.builder.CreateCall(setInvalidParamFn, {invalidParamHandler});
            for (int fd = 0; fd <= 2; ++fd) {
                rt.builder.CreateCall(
                    setmodeFn, {llvm::ConstantInt::get(rt.i32Ty, fd),
                                llvm::ConstantInt::get(rt.i32Ty, 0x8000)});
            }
            auto* argcSlot = rt.builder.CreateAlloca(rt.i32Ty);
            rt.builder.CreateStore(llvm::ConstantInt::get(rt.i32Ty, 0),
                                   argcSlot);
            auto* commandLine = rt.builder.CreateCall(getCommandLineFn, {});
            auto* wideArgv = rt.builder.CreateCall(
                commandLineToArgvFn, {commandLine, argcSlot});
            auto* wideArgc = rt.builder.CreateLoad(rt.i32Ty, argcSlot);
            auto* usable = rt.builder.CreateAnd(
                rt.builder.CreateICmpSGE(
                    wideArgc, llvm::ConstantInt::get(rt.i32Ty, 0)),
                rt.builder.CreateICmpNE(wideArgv, nullPtr(rt)));
            auto* wideStore =
                llvm::BasicBlock::Create(rt.context, "wide.store", capture);
            rt.builder.CreateCondBr(usable, wideStore, unavailable);
            rt.builder.SetInsertPoint(wideStore);
            rt.builder.CreateStore(
                rt.builder.CreateSExt(wideArgc, rt.i64Ty), argcVar);
            rt.builder.CreateStore(wideArgv, argvVar);
            rt.builder.CreateRetVoid();
        } else {
            auto* store =
                llvm::BasicBlock::Create(rt.context, "store", capture);
            auto* argc = capture->getArg(0);
            auto* argv = capture->getArg(1);
            auto* usable = rt.builder.CreateAnd(
                rt.builder.CreateICmpSGE(
                    argc, llvm::ConstantInt::get(rt.i32Ty, 0)),
                rt.builder.CreateICmpNE(argv, nullPtr(rt)));
            rt.builder.CreateCondBr(usable, store, unavailable);
            rt.builder.SetInsertPoint(store);
            rt.builder.CreateStore(rt.builder.CreateSExt(argc, rt.i64Ty),
                                   argcVar);
            rt.builder.CreateStore(argv, argvVar);
            rt.builder.CreateRetVoid();
        }
        rt.builder.SetInsertPoint(unavailable);
        rt.builder.CreateStore(i64(rt, -1), argcVar);
        rt.builder.CreateStore(nullPtr(rt), argvVar);
        rt.builder.CreateRetVoid();
    }

    // cat_process_arg_count() -> i64: argc, or -1 when the
    // entry wrapper never captured (library inspection has no
    // process arguments).
    auto* argCount = rt.defineRuntime("cat_process_arg_count", rt.i64Ty, {});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", argCount);
        rt.builder.SetInsertPoint(entry);
        rt.builder.CreateRet(rt.builder.CreateLoad(rt.i64Ty, argcVar, "argc"));
    }

    // cat_process_arg_copy(index, buf, cap, lossy) -> i64.
    // lossy only matters on Windows, where an unpaired
    // surrogate converts to U+FFFD instead of the
    // invalid-UTF-8 sentinel.
    auto* argCopy = rt.defineRuntime(
        "cat_process_arg_copy", rt.i64Ty,
        {rt.i64Ty, rt.ptrTy, rt.i64Ty, rt.i32Ty});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", argCopy);
        auto* load = llvm::BasicBlock::Create(rt.context, "load", argCopy);
        auto* absent = llvm::BasicBlock::Create(rt.context, "absent", argCopy);
        rt.builder.SetInsertPoint(entry);
        auto* index = argCopy->getArg(0);
        auto* argc = rt.builder.CreateLoad(rt.i64Ty, argcVar, "argc");
        auto* argv = rt.builder.CreateLoad(rt.ptrTy, argvVar, "argv");
        auto* inRange = rt.builder.CreateAnd(
            rt.builder.CreateICmpSGE(index, i64(rt, 0)),
            rt.builder.CreateAnd(
                rt.builder.CreateICmpSLT(index, argc),
                rt.builder.CreateICmpNE(argv, nullPtr(rt))));
        rt.builder.CreateCondBr(inRange, load, absent);
        rt.builder.SetInsertPoint(load);
        auto* slot = rt.builder.CreateInBoundsGEP(rt.ptrTy, argv, index, "slot");
        auto* value = rt.builder.CreateLoad(rt.ptrTy, slot, "arg");
        // Windows argv slots are UTF-16 strings; copy out
        // as strict UTF-8. Linux slots are the OS bytes.
        auto* strict = rt.builder.CreateICmpEQ(
            argCopy->getArg(3), llvm::ConstantInt::get(rt.i32Ty, 0));
        auto* strictFlag = rt.builder.CreateSelect(
            strict, llvm::ConstantInt::get(rt.i32Ty, 1),
            llvm::ConstantInt::get(rt.i32Ty, 0));
        auto* copied = rt.builder.CreateCall(
            rt.windows ? rt.wideCopyOutFn : copyOut,
            {value, argCopy->getArg(1), argCopy->getArg(2), strictFlag},
            "copied");
        rt.builder.CreateRet(copied);
        rt.builder.SetInsertPoint(absent);
        rt.builder.CreateRet(i64(rt, -1));
    }

    // cat_process_env_copy(name, buf, cap) -> i64: getenv
    // stays inside the runtime; only copied bytes and the
    // scalar length cross. -1 when the name is absent (or the
    // name pointer is null, which as_c_str never produces).
    // Windows: the UTF-8 name converts to UTF-16 for
    // _wgetenv and the value converts back strictly, so
    // non-ASCII names and values are exact; an unpaired
    // surrogate in the value is the invalid-UTF-8 sentinel.
    auto* envCopy = rt.defineRuntime(
        "cat_process_env_copy", rt.i64Ty,
        {rt.ptrTy, rt.ptrTy, rt.i64Ty, rt.i32Ty});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", envCopy);
        auto* lookup = llvm::BasicBlock::Create(rt.context, "lookup", envCopy);
        auto* absent = llvm::BasicBlock::Create(rt.context, "absent", envCopy);
        rt.builder.SetInsertPoint(entry);
        auto* name = envCopy->getArg(0);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(name, nullPtr(rt)), absent, lookup);
        rt.builder.SetInsertPoint(lookup);
        if (rt.windows) {
            auto* wideName = rt.builder.CreateCall(rt.utf8ToWideFn, {name});
            auto* wideSlot = rt.builder.CreateAlloca(rt.ptrTy);
            rt.builder.CreateStore(wideName, wideSlot);
            auto* convertFailed = llvm::BasicBlock::Create(
                rt.context, "convert.failed", envCopy);
            auto* wideLookup = llvm::BasicBlock::Create(
                rt.context, "wide.lookup", envCopy);
            auto* wideAbsent = llvm::BasicBlock::Create(
                rt.context, "wide.absent", envCopy);
            auto* wideCopy = llvm::BasicBlock::Create(
                rt.context, "wide.copy", envCopy);
            rt.builder.CreateCondBr(
                rt.builder.CreateICmpEQ(wideName, nullPtr(rt)),
                convertFailed, wideLookup);
            rt.builder.SetInsertPoint(convertFailed);
            // The name is valid UTF-8 by construction, so a
            // conversion failure is allocation failure.
            rt.builder.CreateRet(i64(rt, -13));
            rt.builder.SetInsertPoint(wideLookup);
            auto* value = rt.builder.CreateCall(
                wgetenvFn, {rt.builder.CreateLoad(rt.ptrTy, wideSlot)});
            auto* valueSlot = rt.builder.CreateAlloca(rt.ptrTy);
            rt.builder.CreateStore(value, valueSlot);
            rt.builder.CreateCondBr(
                rt.builder.CreateICmpEQ(value, nullPtr(rt)), wideAbsent,
                wideCopy);
            rt.builder.SetInsertPoint(wideAbsent);
            rt.builder.CreateCall(
                rt.freeFn, {rt.builder.CreateLoad(rt.ptrTy, wideSlot)});
            rt.builder.CreateRet(i64(rt, -1));
            rt.builder.SetInsertPoint(wideCopy);
            auto* strict = rt.builder.CreateICmpEQ(
                envCopy->getArg(3), llvm::ConstantInt::get(rt.i32Ty, 0));
            auto* strictFlag = rt.builder.CreateSelect(
                strict, llvm::ConstantInt::get(rt.i32Ty, 1),
                llvm::ConstantInt::get(rt.i32Ty, 0));
            auto* copied = rt.builder.CreateCall(
                rt.wideCopyOutFn,
                {rt.builder.CreateLoad(rt.ptrTy, valueSlot),
                 envCopy->getArg(1), envCopy->getArg(2), strictFlag},
                "copied");
            auto* copiedSlot = rt.builder.CreateAlloca(rt.i64Ty);
            rt.builder.CreateStore(copied, copiedSlot);
            rt.builder.CreateCall(
                rt.freeFn, {rt.builder.CreateLoad(rt.ptrTy, wideSlot)});
            rt.builder.CreateRet(
                rt.builder.CreateLoad(rt.i64Ty, copiedSlot));
        } else {
            auto* value = rt.builder.CreateCall(getenvFn, {name}, "value");
            auto* copied = rt.builder.CreateCall(
                copyOut,
                {value, envCopy->getArg(1), envCopy->getArg(2),
                 llvm::ConstantInt::get(rt.i32Ty, 1)},
                "copied");
            rt.builder.CreateRet(copied);
        }
        rt.builder.SetInsertPoint(absent);
        rt.builder.CreateRet(i64(rt, -1));
    }

    // cat_process_current_dir_copy(buf, cap) -> i64: the
    // current working directory copied out under the same
    // contract as arg_copy/env_copy (full byte length,
    // min(capacity, length) bytes copied, caller grows and
    // retries). getcwd(NULL, 0) allocates the path inside
    // libc (the POSIX.1-2008 form glibc provides; _wgetcwd
    // is the Windows wide form, converted to UTF-8
    // strictly); the allocation is freed here and never
    // crosses into Cat. On failure the return is
    // -1 - errno (Linux-numbered on both targets), captured
    // immediately after the failing call, so every failure
    // is below zero, code 0 stays distinct from a real
    // length, and std.process can report the exact OS code.
    // An unpaired surrogate in the Windows directory name
    // is the invalid-UTF-8 sentinel instead.
    auto* currentDirCopy = rt.defineRuntime(
        "cat_process_current_dir_copy", rt.i64Ty, {rt.ptrTy, rt.i64Ty});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", currentDirCopy);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", currentDirCopy);
        auto* copy = llvm::BasicBlock::Create(rt.context, "copy", currentDirCopy);
        rt.builder.SetInsertPoint(entry);
        llvm::Value* path = nullptr;
        if (rt.windows) {
            path = rt.builder.CreateCall(
                wgetcwdFn,
                {nullPtr(rt), llvm::ConstantInt::get(rt.i32Ty, 0)}, "cwd");
        } else {
            path = rt.builder.CreateCall(
                getcwdFn, {nullPtr(rt), i64(rt, 0)}, "cwd");
        }
        auto* pathSlot = rt.builder.CreateAlloca(rt.ptrTy);
        rt.builder.CreateStore(path, pathSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(path, nullPtr(rt)), failed, copy);
        rt.builder.SetInsertPoint(failed);
        auto* location = rt.builder.CreateCall(errnoLocationFn, {}, "errno.location");
        llvm::Value* code =
            rt.builder.CreateLoad(rt.i32Ty, location, "errno.code");
        if (rt.windows) {
            code = rt.builder.CreateCall(rt.mapUcrtErrnoFn, {code});
        }
        auto* encoded = rt.builder.CreateSub(
            i64(rt, -1), rt.builder.CreateSExt(code, rt.i64Ty), "encoded");
        rt.builder.CreateRet(encoded);
        rt.builder.SetInsertPoint(copy);
        auto* copied = rt.builder.CreateCall(
            rt.windows ? rt.wideCopyOutFn : copyOut,
            {rt.builder.CreateLoad(rt.ptrTy, pathSlot),
             currentDirCopy->getArg(0), currentDirCopy->getArg(1),
             llvm::ConstantInt::get(rt.i32Ty, 1)},
            "copied");
        auto* copiedSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(copied, copiedSlot);
        rt.builder.CreateCall(
            rt.freeFn, {rt.builder.CreateLoad(rt.ptrTy, pathSlot)});
        rt.builder.CreateRet(rt.builder.CreateLoad(rt.i64Ty, copiedSlot));
    }

    // cat_process_exit(code): the libc exit, never returns.
    // It lives behind the cat_ helper name because the
    // std.process wrapper owns the name `exit` in its module
    // (Cat has one name per function, foreign declarations
    // included). C stdio flushing and atexit handlers are
    // libc's; no Cat cleanup runs, which std.process
    // documents at the wrapper.
    auto* processExit = rt.defineRuntime("cat_process_exit", rt.voidTy, {rt.i32Ty});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", processExit);
        rt.builder.SetInsertPoint(entry);
        rt.builder.CreateCall(exitFn, {processExit->getArg(0)});
        rt.builder.CreateUnreachable();
    }
}

} // namespace claw::native::runtime::detail
