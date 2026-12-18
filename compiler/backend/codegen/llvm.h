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
    std::string_view entryRealm,
    const std::vector<claw::frontend::OirUnitView>& units);
std::string emitNativeLlvmIr(const claw::frontend::LirProgram& program);
std::string emitNativeLlvmIr(
    std::string_view entryRealm,
    const std::vector<claw::frontend::OirUnitView>& units);

} // namespace claw::codegen
