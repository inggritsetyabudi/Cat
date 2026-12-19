#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

std::string LlvmEmitter::emitFunctionDefs() {
    std::ostringstream out;
    bool first = true;
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            if (const auto* fn = std::get_if<LirFunction>(&decl)) {
                if (!first) {
                    out << "\n";
                }
                first = false;
                out << emitFunction(*fn);
            }
        }
    }
    out << emitDropFunctions();
    return out.str();
}

std::string LlvmEmitter::emitNativeEntryWrapper() const {
    const auto* entry = entryFunction();
    if (entry == nullptr) {
        throw std::runtime_error("internal compiler error: native code generation could not resolve the program entry function '" + program.entrySymbol + "'.");
    }

    std::ostringstream out;
    out << "define i32 @main() {\n";
    out << "entry:\n";

    const std::string entrySymbol = quoteGlobal(entry->linkage.symbol);
    if (llvmFunctionReturnType(*entry) == "void") {
        out << "  call void " << entrySymbol << "()\n";
        out << "  ret i32 0\n";
    } else {
        out << "  %entry.result.0 = call i32 " << entrySymbol << "()\n";
        out << "  ret i32 %entry.result.0\n";
    }

    out << "}\n";
    return out.str();
}

std::string LlvmEmitter::emit() {
    std::ostringstream out;
    out << "; ModuleID = 'claw'\n";
    out << "target triple = \"" << nativeTargetTriple() << "\"\n\n";
    // Saturating float->int casts (PRD section 20) for every width the
    // `as` operator can target; unused declarations are harmless.
    for (const char* sign : {"fptosi", "fptoui"}) {
        for (const char* dst : {"i8", "i16", "i32", "i64", "i128"}) {
            out << "declare " << dst << " @llvm." << sign << ".sat." << dst
                << ".f32(float)\n";
            out << "declare " << dst << " @llvm." << sign << ".sat." << dst
                << ".f64(double)\n";
        }
    }
    out << "%claw.slice = type { ptr, i64 }\n";
    out << "%claw.buffer = type { ptr, i64, i64 }\n";

    const auto typeDecls = emitTypeDecls();
    if (!typeDecls.empty()) {
        out << typeDecls << "\n";
    }
    const auto staticGlobals = emitStaticGlobals();
    if (!staticGlobals.empty()) {
        out << staticGlobals << "\n";
    }
    const auto globals = emitStringGlobals();
    if (!globals.empty()) {
        out << globals << "\n";
    }
    const auto definitions = emitFunctionDefs();
    const auto declarations = emitDeclarations();
    if (!declarations.empty()) {
        out << declarations << "\n\n";
    }
    out << definitions;
    if (emitNativeEntry) {
        out << "\n" << emitNativeEntryWrapper();
    }
    return out.str();
}

} // namespace claw::codegen
