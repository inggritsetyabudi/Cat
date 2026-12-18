#pragma once

#include "ir/lir/lir.h"

#include <string>
#include <string_view>
#include <vector>

namespace claw::codegen {

// Existing compiler-host target contract; not a user-selectable cross target.
std::string_view nativeTargetTriple() noexcept;

std::string emitLlvmIr(const claw::frontend::LirProgram& program);
std::string emitLlvmIr(
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units);
std::string emitNativeLlvmIr(const claw::frontend::LirProgram& program);
std::string emitNativeLlvmIr(
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units);

} // namespace claw::codegen
