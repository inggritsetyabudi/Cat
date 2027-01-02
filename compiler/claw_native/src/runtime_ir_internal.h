#pragma once

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>

#include <string>
#include <vector>

namespace claw::native::runtime::detail {

// Shared IR construction state for the Cat runtime definitions.
// One instance builds one runtime module; family files
// (runtime_print/memory/string.cpp) add their claw.runtime.*
// definitions through this builder and call libc only.
struct RuntimeIr {
    llvm::Module& module;
    llvm::LLVMContext& context;
    llvm::IRBuilder<> builder;

    llvm::Type* voidTy;
    llvm::Type* i1Ty;
    llvm::Type* i8Ty;
    llvm::Type* i16Ty;
    llvm::Type* i32Ty;
    llvm::Type* i64Ty;
    llvm::Type* i128Ty;
    llvm::Type* floatTy;
    llvm::Type* doubleTy;
    llvm::PointerType* ptrTy;
    llvm::StructType* sliceTy;  // {ptr, i64}
    llvm::StructType* bufferTy; // {ptr, i64, i64}
    // Set/Map hashed header {ptr, live, cap, used, first_live}
    // (dense berlubang, i48; runtime_smq.cpp owns the layout).
    llvm::StructType* hashedBufferTy;
    // Queue header {ptr, len, cap, head} (i50 head offset;
    // runtime_vec.cpp owns the layout).
    llvm::StructType* queueBufferTy;
    llvm::StructType* arenaTy;  // {ptr blocks, i64 len, cap, generation, tag, stride, alignment, block_slots}

    llvm::Function* mallocFn;
    llvm::Function* reallocFn;
    llvm::Function* freeFn;
    llvm::Function* memcpyFn;
    llvm::Function* memcmpFn;
    llvm::Function* fwriteFn;
    llvm::Function* fputcFn;
    llvm::Function* fputsFn;
    llvm::Function* fprintfFn;
    llvm::Function* snprintfFn;
    llvm::Function* fflushFn;
    llvm::Function* abortFn;

    // Windows MSVC/UCRT target: stdout/stderr are not exported
    // globals; __acrt_iob_func(1/2) returns the FILE*. On
    // GNU/Linux the glibc globals are loaded directly.
    bool windows = false;
    llvm::Function* iobFn = nullptr;
    llvm::GlobalVariable* stdoutVar = nullptr;
    llvm::GlobalVariable* stderrVar = nullptr;

    // Private IR helpers, defined in runtime_ir.cpp.
    llvm::Function* writeBytesFn;  // void(ptr, i64)
    llvm::Function* writeU128Fn;   // void(i128)
    llvm::Function* writeI128Fn;   // void(i128)
    llvm::Function* finishPrintFn; // void(i1)
    llvm::Function* fatalFn;       // void(ptr) noreturn-ish: fputs+abort

    explicit RuntimeIr(llvm::Module& module);

    llvm::Value* cstr(const std::string& text);
    llvm::Value* loadStdout();
    llvm::Value* loadStderr();
    llvm::Function* declareLibc(const char* name, llvm::Type* result,
                                std::vector<llvm::Type*> params,
                                bool variadic = false);
    llvm::Function* defineRuntime(const char* name, llvm::Type* result,
                                  std::vector<llvm::Type*> params);
    llvm::Function* defineInternal(const char* name, llvm::Type* result,
                                   std::vector<llvm::Type*> params);
    // Emits fputs(message, stderr); abort(); unreachable at the current
    // insert point. Caller must have terminated the block flow after it.
    void emitFatal(const std::string& message);
    // Terminate a fatal path: abort() on GNU/Linux (exit
    // 134 via SIGABRT), ExitProcess(134) on Windows where
    // UCRT abort() fast-fails with 0xC0000409 instead.
    void emitAbort();
};

void addPrintDefinitions(RuntimeIr& rt);
// claw.runtime.show.<kind>(value, buffer) -> length: the Show text
// conversion f-string interpolation expands to, sharing the print
// formats above so both surfaces render a value identically.
void addShowDefinitions(RuntimeIr& rt);
void addMemoryDefinitions(RuntimeIr& rt);
void addVecDefinitions(RuntimeIr& rt);
// Set/Map hybrid hash index behind the dense berlubang
// insertion-order buffer (runtime_smq.cpp):
// smq.reserve/commit/reindex/index_insert/remove_at.
void addSmqDefinitions(RuntimeIr& rt);
void addStringDefinitions(RuntimeIr& rt);
// claw.runtime.stack_guard.install(): SIGSEGV handler on an
// alternate signal stack turning main-thread stack exhaustion
// into a named fatal; called once by the native entry wrapper.
void addStackGuardDefinitions(RuntimeIr& rt);
// claw_process_capture/arg_count/arg_copy/env_copy (i67) and
// cat_process_current_dir_copy (i72): the
// entry wrapper captures argc/argv; std.process copies argument
// and environment bytes out through scalar-length helpers, so
// no C pointer ever crosses into Cat (runtime_process.cpp).
void addProcessDefinitions(RuntimeIr& rt);

} // namespace claw::native::runtime::detail
