// Test-only artifact generator: writes the runtime IR text
// (emitRuntimeIrText) to the path given as argv[1], so test relink
// plumbing can relink program IR with the IR runtime (e.g. under
// target sanitizers). Not installed and not user surface; user
// builds link the runtime object in-process and never take this path.
#include "claw_native/src/runtime_object.h"

#include <exception>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: claw-runtime-ir <output.ll>\n";
        return 1;
    }
    try {
        const std::string irText = claw::native::runtime::emitRuntimeIrText(
            claw::native::runtime::runtimeManifest().targetTriple);
        std::ofstream out(argv[1], std::ios::binary | std::ios::trunc);
        if (!out) {
            std::cerr << "claw-runtime-ir: cannot open output file: " << argv[1] << "\n";
            return 1;
        }
        out << irText;
        out.flush();
        if (!out) {
            std::cerr << "claw-runtime-ir: failed writing output file: " << argv[1] << "\n";
            return 1;
        }
    } catch (const std::exception& error) {
        std::cerr << "claw-runtime-ir: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
