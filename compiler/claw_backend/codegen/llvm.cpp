#include "claw_backend/codegen/llvm.h"

namespace claw::codegen {

// Host triple only (docs/design/platform-expansion.md): the
// architecture half must follow the host CPU on every OS --
// a Windows ARM64 host reporting the x86_64 triple would
// fingerprint and (once a backend exists there) emit for the
// wrong machine. Clang/GCC define __aarch64__ on all three
// OSes; MSVC defines _M_ARM64 instead, so both are named.
// This selects a name only: it does not claim a native
// backend on any host but GNU/Linux x86_64, which the CMake
// and native_object.cpp gates still enforce.
std::string_view nativeTargetTriple() noexcept {
#if defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
    return "aarch64-apple-darwin";
#else
    return "x86_64-apple-darwin";
#endif
#elif defined(_WIN32)
#if defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64-w64-windows-gnu";
#else
    return "x86_64-w64-windows-gnu";
#endif
#elif defined(__linux__)
#if defined(__aarch64__)
    return "aarch64-unknown-linux-gnu";
#else
    return "x86_64-unknown-linux-gnu";
#endif
#else
    return "x86_64-unknown-unknown";
#endif
}

} // namespace claw::codegen
