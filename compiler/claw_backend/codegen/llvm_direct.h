#pragma once

#include "claw_ir/lir/lir.h"

#include <filesystem>
#include <map>
#include <string>

namespace claw::codegen {

// Direct LIR -> LLVM Module API path. Admission runs before any artifact
// is written; a rejected program throws and leaves prior artifacts intact.
// Returns the verified pre-optimization IR as printed by LLVM, which is
// the .ll artifact contract for this backend.
// Admission only, no artifact touched. The driver runs this before
// creating the output directory so a rejected build leaves no trace.
// modulePaths (module name -> source path) lets a coded admission
// diagnostic point at the defining module's file.
void admitDirectNativeProgram(
    const claw::frontend::LirProgram& program,
    const std::map<std::string, std::string>& modulePaths = {});

std::string emitDirectNativeObject(
    const claw::frontend::LirProgram& program,
    const std::filesystem::path& output,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths = {});

// Inspection (claw llvm): admission + direct builder + verification,
// printing exactly the verified pre-optimization IR the default
// build writes as its .ll artifact. No object is emitted.
std::string emitDirectNativeIr(
    const claw::frontend::LirProgram& program,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths = {});

} // namespace claw::codegen
