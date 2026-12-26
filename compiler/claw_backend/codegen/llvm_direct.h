#pragma once

#include "claw_ir/lir/lir.h"

#include <filesystem>
#include <map>
#include <string>

namespace claw::codegen {

// Direct LIR -> LLVM Module API path. Admission runs before any artifact
// is written; a rejected program throws and leaves prior artifacts intact.
// Building materializes no IR text and writes no .ll file; IR is
// printed only when explicitly requested through `claw llvm`.
// Admission only, no artifact touched. The driver runs this before
// creating the output directory so a rejected build leaves no trace.
// modulePaths (module name -> source path) lets a coded admission
// diagnostic point at the defining module's file.
void admitDirectNativeProgram(
    const claw::frontend::LirProgram& program,
    const std::map<std::string, std::string>& modulePaths = {});

void emitDirectNativeObject(
    const claw::frontend::LirProgram& program,
    const std::filesystem::path& output,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths = {});

// Fd form: object bytes go to the caller's held staging
// descriptor, never to a path (see finishNativeModuleFd).
void emitDirectNativeObjectFd(
    const claw::frontend::LirProgram& program,
    int outputFd,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths = {});

// Inspection (claw llvm): admission + direct builder + verification.
// Without optimize, prints the verified program IR a debug build
// lowers (a library module without fn main is admitted, with no
// entry wrapper). With optimize (`claw llvm --release`), admission
// is exactly a release build's (entry required) and the printed IR
// is the exact merged whole-program module a release build links:
// runtime merged in, internalized outside the preserve list,
// globaldce + O2. No object is emitted and nothing is written.
std::string emitDirectNativeIr(
    const claw::frontend::LirProgram& program,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths = {});

} // namespace claw::codegen
