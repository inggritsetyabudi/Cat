// Test-only artifact generator. Three modes, none is user surface
// (user builds link the runtime in-process and never take this path):
//
//   claw-runtime-ir <output.ll>
//       Writes the runtime IR text (emitRuntimeIrText) so test
//       relink plumbing can relink program IR with the IR runtime.
//
//   claw-runtime-ir --whole-program-sanitizer <program.ll> <output.ll>
//       Writes the merged program+runtime module after the exact
//       release whole-program transform (internalize except the
//       preserve list, globaldce + O2), marked `sanitize_address`,
//       so a clang ASan/LSan relink instruments the combined module
//       release emits. A bare `-fsanitize=address` relink of the
//       separate program/runtime IR instruments no memory access
//       (no function carries the attribute); see
//       compiler/claw_backend/optimization/README.md.
//
//   claw-runtime-ir --sanitizer-library <program.ll> <output.ll>
//       Library form of the above for a module without `main`:
//       merged+marked module with `share` exports preserved (no
//       internalize/globaldce) for C-harness suites.
#include "claw_native/src/runtime_object.h"

#include <exception>
#include <fstream>
#include <iostream>
#include <string>

namespace {

bool writeText(const char* path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "claw-runtime-ir: cannot open output file: " << path << "\n";
        return false;
    }
    out << text;
    out.flush();
    if (!out) {
        std::cerr << "claw-runtime-ir: failed writing output file: " << path << "\n";
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2) {
            const std::string irText = claw::native::runtime::emitRuntimeIrText(
                claw::native::runtime::runtimeManifest().targetTriple);
            return writeText(argv[1], irText) ? 0 : 1;
        }
        if (argc == 4 &&
            std::string(argv[1]) == "--whole-program-sanitizer") {
            const std::string irText =
                claw::native::runtime::emitWholeProgramSanitizerIrText(argv[2]);
            return writeText(argv[3], irText) ? 0 : 1;
        }
        if (argc == 4 &&
            std::string(argv[1]) == "--sanitizer-library") {
            const std::string irText =
                claw::native::runtime::emitSanitizerLibraryIrText(argv[2]);
            return writeText(argv[3], irText) ? 0 : 1;
        }
        std::cerr << "usage: claw-runtime-ir <output.ll>\n"
                     "       claw-runtime-ir --whole-program-sanitizer "
                     "<program.ll> <output.ll>\n"
                     "       claw-runtime-ir --sanitizer-library "
                     "<program.ll> <output.ll>\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "claw-runtime-ir: " << error.what() << "\n";
        return 1;
    }
}
