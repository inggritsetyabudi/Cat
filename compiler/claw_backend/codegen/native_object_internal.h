#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace llvm {
class Module;
} // namespace llvm

namespace claw::codegen {

// Shared target contract for the text-parse and direct-API paths: triple
// and DataLayout validation, verification before and after the optional
// O2 pipeline, object emission, and staged publication that never
// truncates a prior object on failure. Returns the verified
// pre-optimization IR: preserved_ir spelling when the caller supplies it
// (text path), otherwise the module printer output (direct path).
std::string finishNativeModule(
    std::unique_ptr<llvm::Module> module,
    const std::filesystem::path& output,
    bool optimize,
    std::optional<std::string> preserved_ir = std::nullopt);

// Release whole-program finish: link the runtime module (built in the
// same LLVMContext) into the program module, internalize every
// definition except the audited preserve list (see native_object.cpp),
// run globaldce + the O2 pipeline over the merged module so runtime
// helpers inline/specialize across the old object boundary, verify,
// and emit one object with function/data sections. Returns the
// verified pre-merge program IR, so the .ll artifact contract is the
// same program-only spelling the debug path writes. Debug never takes
// this path: it keeps the faithful two-object layout.
std::string finishWholeProgramModule(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime,
    const std::filesystem::path& output);

// Inspection only: same triple/DataLayout validation and verifier as
// finishNativeModule, then print. No optimization, no object.
std::string printVerifiedNativeModule(std::unique_ptr<llvm::Module> module);

} // namespace claw::codegen
