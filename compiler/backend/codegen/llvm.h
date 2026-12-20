#pragma once

#include <string_view>

namespace claw::codegen {

// Existing compiler-host target contract; not a user-selectable cross target.
std::string_view nativeTargetTriple() noexcept;

} // namespace claw::codegen
