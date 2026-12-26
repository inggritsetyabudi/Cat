#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace llvm {
class Module;
} // namespace llvm

namespace claw::codegen {

// Shared target contract for the text-parse and direct-API paths: triple
// and DataLayout validation, verification before and after the optional
// O2 pipeline, object emission, and staged publication that never
// truncates a prior object on failure. No IR text is materialized:
// `claw build`/`run` write no .ll artifact, and IR inspection is the
// explicit `claw llvm` command (printVerifiedNativeModule /
// printWholeProgramModule below).
void finishNativeModule(
    std::unique_ptr<llvm::Module> module,
    const std::filesystem::path& output,
    bool optimize);

// Fd form: the object bytes are written to the caller's
// already-open staging descriptor (created O_EXCL inside a
// pinned directory), never to a path. A staging name swapped
// for a symlink or a regular sentinel file during emission
// therefore cannot redirect the write or be replaced by a
// rename over it (integration batch 32); the caller publishes the
// staging identity it held all along.
void finishNativeModuleFd(
    std::unique_ptr<llvm::Module> module,
    int outputFd,
    bool optimize);

// Release whole-program finish: link the runtime module (built in the
// same LLVMContext) into the program module, internalize every
// definition except the audited preserve list (see native_object.cpp),
// run globaldce + the O2 pipeline over the merged module so runtime
// helpers inline/specialize across the old object boundary, verify,
// and emit one object with function/data sections. No IR text is
// materialized. Debug never takes this path: it keeps the faithful
// two-object layout.
void finishWholeProgramModule(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime,
    const std::filesystem::path& output);

// Fd form of finishWholeProgramModule; see
// finishNativeModuleFd.
void finishWholeProgramModuleFd(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime,
    int outputFd);

// Inspection only (`claw llvm`): same triple/DataLayout validation
// and verifier as finishNativeModule, then print the verified
// program IR. No optimization, no object, nothing written to disk.
std::string printVerifiedNativeModule(std::unique_ptr<llvm::Module> module);

// Test-only sanitizer evidence: run the exact release whole-program
// transform above (link runtime into program, internalize except the
// audited preserve list, globaldce + O2, verifier at each stage) and
// return the merged module as IR text with `sanitize_address` on
// every defined function except the stack-guard signal handler
// (async-signal context on an alternate stack; it chains foreign
// faults to the previously installed handler, which under a sanitizer
// relink is ASan's own). The attribute is the load-bearing part:
// clang's ASan pass instruments only functions carrying it, so a
// bare `-fsanitize=address` relink of Cat program/runtime IR (which
// carries no such attribute) links the sanitizer runtime and its
// interceptors (LSan, allocator checks) but instruments no memory
// access at all -- measured 25 Dec 2026, a deliberate heap overflow
// through an escaping pointer exited 0 unreported without the
// attribute and is reported with it. There is no equivalent IR
// attribute/pass for UBSan in LLVM 23 (its checks are inserted by
// the C frontend from source semantics), so `-fsanitize=undefined`
// on this IR creates no checks; that limit is sealed in
// compiler/claw_backend/optimization/README.md, not hidden here.
// Not user surface: no CLI/config selects this, user builds never
// take this path. Input that is already a merged program+runtime
// module (the exact output of `claw llvm --release`, recognized
// by defined claw.runtime.* functions) is marked as-is instead
// of merging the runtime a second time into a raw LLVM
// multiply-defined error; any other defined-symbol overlap with
// the runtime is a named error naming the colliding symbol.
std::string emitWholeProgramSanitizerIr(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime);

// Test-only sanitizer evidence for a library module (no `main`,
// `share` exports called by a C harness): link the runtime into
// the program module and mark every defined function
// `sanitize_address` exactly as above, but without internalize/
// globaldce/O2, which would delete the exports the harness
// calls. Same attribute contract and UBSan limit as above.
// Not user surface.
std::string emitSanitizerLibraryIr(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime);

// Inspection only (`claw llvm --release`): the exact whole-program
// module a release build links -- same runtime merge, internalize
// preserve list, globaldce + O2 pipeline, and verifier as
// finishWholeProgramModule -- printed instead of emitted as an
// object. Nothing is written to disk.
std::string printWholeProgramModule(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime);

} // namespace claw::codegen
