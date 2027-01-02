#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/Support/Alignment.h>

#include <cstdint>
#include <string>

namespace claw::native::runtime::detail {
namespace {

// Stack-overflow guard (ratified design decision, 2026-12-24): a SIGSEGV handler on an
// alternate signal stack, installed once by the native entry
// wrapper before user code runs, so main-thread stack exhaustion
// ends in a named fatal instead of a silent SIGSEGV. Zero per-call
// overhead: nothing is emitted at call sites.
//
// GNU/Linux x86_64 only, like the rest of the runtime IR; the
// struct offsets below are the glibc x86_64 layouts (verified
// against <signal.h>/<ucontext.h> offsetof on the target):
//   siginfo_t:  si_code at 8, si_addr at 16
//   ucontext_t: uc_mcontext.gregs[REG_RSP] at 160
//   sigaction:  sa_handler at 0, sa_flags at 136, size 152
//   stack_t:    ss_sp at 0, ss_flags at 8, ss_size at 16, size 24
//   rlimit:     rlim_cur at 0, size 16; RLIMIT_STACK is 3
//
// A fault is reported as stack overflow only when it looks like
// stack exhaustion: a hardware fault code (SEGV_MAPERR/SEGV_ACCERR)
// at an address near the faulting stack pointer and, when the main
// stack low bound was estimated at install time, just below it
// (within one huge frame's reach). The estimate is
// __libc_stack_end - RLIMIT_STACK, deliberately allocation-free
// (pthread_getattr_np allocates, which would perturb the program's
// allocator behaviour before user code runs); it lands a few KiB
// below the true low bound, absorbed by the tolerance below.
// Every other SIGSEGV
// keeps its original behaviour: a handler installed before the
// program started is chained to, SIG_IGN is preserved, and
// otherwise the default action is restored and the signal
// re-raised so the process still dies by SIGSEGV. A wild fault
// that happens to land inside the window above is indistinguishable
// from exhaustion and is reported as overflow; that is the honest
// limit of the discrimination.
//
// The alternate stack is per-thread and only the main thread gets
// one: Cat has no threading yet, and a thread spawned by foreign
// code is not covered (its overflow faults do not match the main
// stack window and fall through to the previous/default action).
// The handler is async-signal-safe: write(2) and _exit only on the
// overflow path; sigaction/raise on the restore path are on the
// POSIX async-signal-safe list. Install is best effort: if
// sigaltstack/sigaction fails the program runs unguarded rather
// than not at all.

constexpr std::int64_t kAltStackSize = 65536;
constexpr std::int32_t kSigsegv = 11;
constexpr std::int32_t kSaSiginfo = 4;
constexpr std::int32_t kSaOnstack = 0x08000000;
constexpr std::int64_t kBelowRspWindow = 1 << 20;   // push/call/red zone
constexpr std::int64_t kAboveRspWindow = 16 << 20;  // huge-frame first touch
constexpr std::int64_t kAboveRspNoBounds = 4096;
constexpr std::int64_t kBelowStackLow = 64 << 20;   // one huge frame's reach
constexpr std::int64_t kAboveStackLow = 256 << 10;  // estimate error margin
constexpr std::int32_t kOverflowExitCode = 101;
const std::string kOverflowMessage =
    "fatal: stack overflow; the call stack exhausted its space. "
    "Reduce the recursion depth or rewrite the recursion as a loop.\n";

llvm::Value* byteOffset(RuntimeIr& rt, llvm::Value* base, std::int64_t offset) {
    return rt.builder.CreateGEP(
        rt.i8Ty, base, llvm::ConstantInt::get(rt.i64Ty, offset));
}

llvm::AllocaInst* byteBuffer(RuntimeIr& rt, std::uint64_t size, const char* name) {
    auto* buffer = rt.builder.CreateAlloca(
        llvm::ArrayType::get(rt.i8Ty, size), nullptr, name);
    buffer->setAlignment(llvm::Align(8));
    return buffer;
}

void zeroBuffer(RuntimeIr& rt, llvm::Value* buffer, std::uint64_t size) {
    rt.builder.CreateMemSet(buffer, llvm::ConstantInt::get(rt.i8Ty, 0),
                            llvm::ConstantInt::get(rt.i64Ty, size),
                            llvm::Align(8));
}

} // namespace

void addStackGuardDefinitions(RuntimeIr& rt) {
    auto& builder = rt.builder;
    if (rt.windows) {
        // Windows form of the same contract: a vectored
        // exception handler (first in chain) recognises
        // EXCEPTION_STACK_OVERFLOW (0xC00000FD), restores the
        // guard page with _resetstkoflw, writes the named
        // fatal with _write(2) and exits 101. Every other
        // exception returns EXCEPTION_CONTINUE_SEARCH (0),
        // preserving the original behaviour. Install is best
        // effort, exactly like the POSIX form.
        auto* writeFn = rt.declareLibc("_write", rt.i32Ty,
                                       {rt.i32Ty, rt.ptrTy, rt.i32Ty});
        auto* exitProcessFn = rt.declareLibc("ExitProcess", rt.voidTy,
                                             {rt.i32Ty});
        exitProcessFn->addFnAttr(llvm::Attribute::NoReturn);
        auto* resetFn = rt.declareLibc("_resetstkoflw", rt.i32Ty, {});
        auto* addVehFn = rt.declareLibc(
            "AddVectoredExceptionHandler", rt.ptrTy, {rt.i32Ty, rt.ptrTy});
        llvm::Value* message = rt.cstr(kOverflowMessage);
        auto* handler = rt.defineInternal(
            "claw.runtime.internal.stack_guard_handler", rt.i32Ty,
            {rt.ptrTy});
        {
            auto* entry = llvm::BasicBlock::Create(rt.context, "entry", handler);
            auto* overflow =
                llvm::BasicBlock::Create(rt.context, "overflow", handler);
            auto* foreign =
                llvm::BasicBlock::Create(rt.context, "foreign", handler);
            builder.SetInsertPoint(entry);
            auto* record = builder.CreateLoad(rt.ptrTy, handler->getArg(0));
            auto* code = builder.CreateLoad(rt.i32Ty, record);
            builder.CreateCondBr(
                builder.CreateICmpEQ(
                    code, llvm::ConstantInt::get(
                              rt.i32Ty, static_cast<std::int32_t>(0xC00000FDu))),
                overflow, foreign);
            builder.SetInsertPoint(overflow);
            builder.CreateCall(resetFn, {});
            builder.CreateCall(
                writeFn,
                {llvm::ConstantInt::get(rt.i32Ty, 2), message,
                 llvm::ConstantInt::get(
                     rt.i32Ty,
                     static_cast<std::int32_t>(kOverflowMessage.size()))});
            builder.CreateCall(
                exitProcessFn,
                {llvm::ConstantInt::get(rt.i32Ty, kOverflowExitCode)});
            builder.CreateUnreachable();
            builder.SetInsertPoint(foreign);
            builder.CreateRet(llvm::ConstantInt::get(rt.i32Ty, 0));
        }
        auto* install = rt.defineRuntime(
            "claw.runtime.stack_guard.install", rt.voidTy, {});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", install);
        builder.SetInsertPoint(entry);
        builder.CreateCall(addVehFn,
                           {llvm::ConstantInt::get(rt.i32Ty, 1), handler});
        builder.CreateRetVoid();
        return;
    }
    auto* nullPtr = llvm::ConstantPointerNull::get(rt.ptrTy);
    auto i32 = [&](std::int32_t value) {
        return llvm::ConstantInt::get(rt.i32Ty, value);
    };
    auto i64 = [&](std::int64_t value) {
        return llvm::ConstantInt::get(rt.i64Ty, value);
    };

    auto* sigactionFn = rt.declareLibc("sigaction", rt.i32Ty,
                                       {rt.i32Ty, rt.ptrTy, rt.ptrTy});
    auto* sigaltstackFn = rt.declareLibc("sigaltstack", rt.i32Ty,
                                         {rt.ptrTy, rt.ptrTy});
    auto* getrlimitFn = rt.declareLibc("getrlimit", rt.i32Ty,
                                       {rt.i32Ty, rt.ptrTy});
    // glibc's stack-top pointer (defined by the dynamic linker,
    // pulled in through the libc.so linker script's AS_NEEDED).
    auto* libcStackEnd = new llvm::GlobalVariable(
        rt.module, rt.ptrTy, false, llvm::GlobalValue::ExternalLinkage,
        nullptr, "__libc_stack_end");
    auto* writeFn = rt.declareLibc("write", rt.i64Ty,
                                   {rt.i32Ty, rt.ptrTy, rt.i64Ty});
    auto* exitFn = rt.declareLibc("_exit", rt.voidTy, {rt.i32Ty});
    exitFn->addFnAttr(llvm::Attribute::NoReturn);
    auto* raiseFn = rt.declareLibc("raise", rt.i32Ty, {rt.i32Ty});

    // Alternate signal stack and handler state. Private globals;
    // written once by install, read by the handler.
    auto* altStack = new llvm::GlobalVariable(
        rt.module, llvm::ArrayType::get(rt.i8Ty, kAltStackSize), false,
        llvm::GlobalValue::PrivateLinkage,
        llvm::ConstantAggregateZero::get(
            llvm::ArrayType::get(rt.i8Ty, kAltStackSize)),
        "claw.runtime.stack_guard.alt_stack");
    altStack->setAlignment(llvm::Align(16));
    auto* prevHandler = new llvm::GlobalVariable(
        rt.module, rt.ptrTy, false, llvm::GlobalValue::PrivateLinkage,
        nullPtr, "claw.runtime.stack_guard.prev_handler");
    auto* stackLow = new llvm::GlobalVariable(
        rt.module, rt.i64Ty, false, llvm::GlobalValue::PrivateLinkage,
        i64(0), "claw.runtime.stack_guard.stack_low");
    llvm::Value* message = rt.cstr(kOverflowMessage);

    auto* handler = rt.defineInternal(
        "claw.runtime.internal.stack_guard_handler", rt.voidTy,
        {rt.i32Ty, rt.ptrTy, rt.ptrTy});
    { // handler(signum, siginfo, ucontext) on the alternate stack.
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", handler);
        auto* bounds = llvm::BasicBlock::Create(rt.context, "bounds", handler);
        auto* overflow = llvm::BasicBlock::Create(rt.context, "overflow", handler);
        auto* foreign = llvm::BasicBlock::Create(rt.context, "foreign", handler);
        auto* chain = llvm::BasicBlock::Create(rt.context, "chain", handler);
        auto* ignore = llvm::BasicBlock::Create(rt.context, "ignore", handler);
        auto* restore = llvm::BasicBlock::Create(rt.context, "restore", handler);
        auto* signum = handler->getArg(0);
        auto* info = handler->getArg(1);
        auto* ucontext = handler->getArg(2);

        builder.SetInsertPoint(entry);
        auto* code = builder.CreateLoad(rt.i32Ty, byteOffset(rt, info, 8));
        auto* fault = builder.CreatePtrToInt(
            builder.CreateLoad(rt.ptrTy, byteOffset(rt, info, 16)), rt.i64Ty);
        auto* rsp = builder.CreateLoad(rt.i64Ty, byteOffset(rt, ucontext, 160));
        auto* hardwareFault = builder.CreateOr(
            builder.CreateICmpEQ(code, i32(1)),   // SEGV_MAPERR
            builder.CreateICmpEQ(code, i32(2)));  // SEGV_ACCERR
        auto* nearRsp = builder.CreateAnd(
            builder.CreateICmpSGE(
                fault, builder.CreateSub(rsp, i64(kBelowRspWindow))),
            builder.CreateICmpSLE(
                fault, builder.CreateAdd(rsp, i64(kAboveRspWindow))));
        builder.CreateCondBr(builder.CreateAnd(hardwareFault, nearRsp),
                             bounds, foreign);

        builder.SetInsertPoint(bounds);
        auto* low = builder.CreateLoad(rt.i64Ty, stackLow);
        auto* inGuardRegion = builder.CreateAnd(
            builder.CreateICmpSLT(fault,
                                  builder.CreateAdd(low, i64(kAboveStackLow))),
            builder.CreateICmpSGE(
                fault, builder.CreateSub(low, i64(kBelowStackLow))));
        auto* justBelowRsp = builder.CreateICmpSLE(
            fault, builder.CreateAdd(rsp, i64(kAboveRspNoBounds)));
        auto* isOverflow = builder.CreateSelect(
            builder.CreateICmpNE(low, i64(0)), inGuardRegion, justBelowRsp);
        builder.CreateCondBr(isOverflow, overflow, foreign);

        builder.SetInsertPoint(overflow);
        builder.CreateCall(writeFn, {i32(2), message,
                                     i64(static_cast<std::int64_t>(
                                         kOverflowMessage.size()))});
        builder.CreateCall(exitFn, {i32(kOverflowExitCode)});
        builder.CreateUnreachable();

        builder.SetInsertPoint(foreign);
        auto* prev = builder.CreateLoad(rt.ptrTy, prevHandler);
        auto* prevBits = builder.CreatePtrToInt(prev, rt.i64Ty);
        auto* checkIgnore =
            llvm::BasicBlock::Create(rt.context, "check.ignore", handler);
        builder.CreateCondBr(builder.CreateICmpUGT(prevBits, i64(1)),
                             chain, checkIgnore);
        builder.SetInsertPoint(checkIgnore);
        builder.CreateCondBr(builder.CreateICmpEQ(prevBits, i64(1)),
                             ignore, restore);

        builder.SetInsertPoint(chain);
        // A plain (non-SA_SIGINFO) previous handler simply ignores
        // the extra register arguments under the SysV ABI.
        auto* prevType = llvm::FunctionType::get(
            rt.voidTy, {rt.i32Ty, rt.ptrTy, rt.ptrTy}, false);
        builder.CreateCall(prevType, prev, {signum, info, ucontext});
        builder.CreateRetVoid();

        builder.SetInsertPoint(ignore);
        builder.CreateRetVoid();

        builder.SetInsertPoint(restore);
        // SIG_DFL (zeroed handler) plus re-raise: the pending
        // signal is delivered when this handler returns and the
        // mask is restored, so raise()-delivered SIGSEGV dies too
        // instead of being swallowed; a hardware fault would
        // re-fault on the same instruction either way.
        auto* action = byteBuffer(rt, 152, "action");
        zeroBuffer(rt, action, 152);
        builder.CreateCall(sigactionFn, {i32(kSigsegv), action, nullPtr});
        builder.CreateCall(raiseFn, {i32(kSigsegv)});
        builder.CreateRetVoid();
    }

    auto* install = rt.defineRuntime("claw.runtime.stack_guard.install",
                                     rt.voidTy, {});
    { // install(): stack bounds, alternate stack, handler. Once,
      // from the entry wrapper, before any user code.
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", install);
        auto* storeLow = llvm::BasicBlock::Create(rt.context, "store.low", install);
        auto* setup = llvm::BasicBlock::Create(rt.context, "setup", install);
        auto* storePrev = llvm::BasicBlock::Create(rt.context, "store.prev", install);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", install);

        builder.SetInsertPoint(entry);
        auto* limit = byteBuffer(rt, 16, "limit");
        auto* altStackArg = byteBuffer(rt, 24, "alt.stack.arg");
        auto* action = byteBuffer(rt, 152, "action");
        auto* oldAction = byteBuffer(rt, 152, "old.action");
        // Allocation-free low-bound estimate: stack top minus the
        // stack rlimit. A finite positive rlim_cur is required;
        // RLIM_INFINITY (-1) or a getrlimit failure leaves the
        // bound unknown and the handler uses its narrower window.
        auto* getrlimitRc = builder.CreateCall(getrlimitFn, {i32(3), limit});
        auto* limitCur = builder.CreateLoad(rt.i64Ty, byteOffset(rt, limit, 0));
        auto* usableLimit = builder.CreateAnd(
            builder.CreateICmpEQ(getrlimitRc, i32(0)),
            builder.CreateICmpSGT(limitCur, i64(0)));
        builder.CreateCondBr(usableLimit, storeLow, setup);

        builder.SetInsertPoint(storeLow);
        auto* stackTop = builder.CreatePtrToInt(
            builder.CreateLoad(rt.ptrTy, libcStackEnd), rt.i64Ty);
        builder.CreateStore(builder.CreateSub(stackTop, limitCur), stackLow);
        builder.CreateBr(setup);

        builder.SetInsertPoint(setup);
        zeroBuffer(rt, altStackArg, 24);
        builder.CreateStore(altStack, byteOffset(rt, altStackArg, 0));
        builder.CreateStore(i64(kAltStackSize),
                            byteOffset(rt, altStackArg, 16));
        builder.CreateCall(sigaltstackFn, {altStackArg, nullPtr});
        zeroBuffer(rt, action, 152);
        builder.CreateStore(handler, byteOffset(rt, action, 0));
        builder.CreateStore(i32(kSaSiginfo | kSaOnstack),
                            byteOffset(rt, action, 136));
        auto* sigactionRc = builder.CreateCall(
            sigactionFn, {i32(kSigsegv), action, oldAction});
        builder.CreateCondBr(builder.CreateICmpEQ(sigactionRc, i32(0)),
                             storePrev, done);

        builder.SetInsertPoint(storePrev);
        builder.CreateStore(
            builder.CreateLoad(rt.ptrTy, byteOffset(rt, oldAction, 0)),
            prevHandler);
        builder.CreateBr(done);

        builder.SetInsertPoint(done);
        builder.CreateRetVoid();
    }
}

} // namespace claw::native::runtime::detail
