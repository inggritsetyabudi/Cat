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

// Inspection only: same triple/DataLayout validation and verifier as
// finishNativeModule, then print. No optimization, no object.
std::string printVerifiedNativeModule(std::unique_ptr<llvm::Module> module);

} // namespace claw::codegen
