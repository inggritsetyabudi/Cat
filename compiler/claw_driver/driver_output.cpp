#include "claw_driver/driver_internal.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {

bool standardErrorIsTerminal() {
#if defined(_WIN32)
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

bool standardOutputIsTerminal() {
#if defined(_WIN32)
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(fileno(stdout)) != 0;
#endif
}

bool streamColorEnabled(bool toStderr) {
    const bool terminal =
        toStderr ? standardErrorIsTerminal() : standardOutputIsTerminal();
    if (!terminal || std::getenv("NO_COLOR") != nullptr) {
        return false;
    }
#if defined(_WIN32)
    // Windows always uses plain text: no color is claimed or
    // emitted there (Windows CLI behavior is not live-proven;
    // the proven target is GNU/Linux x86_64).
    return false;
#else
    // TERM must name a color-capable terminal: unset, empty,
    // and "dumb" are all plain (integration batch 30: unset/empty used
    // to color, contradicting the help/docs contract).
    const char* term = std::getenv("TERM");
    return term != nullptr && std::string_view(term) != "" &&
           std::string_view(term) != "dumb";
#endif
}

bool diagnosticColorEnabled() {
    return streamColorEnabled(true);
}

std::string cliErrorPrefix() {
    return diagnosticColorEnabled() ? "\033[1;31merror:\033[0m " : "error: ";
}

std::string cliHelpPrefix() {
    return diagnosticColorEnabled() ? "\033[36m = help:\033[0m " : " = help: ";
}

std::string colorizeDiagnosticToken(std::string text, std::string_view token, std::string_view color) {
    size_t position = 0;
    while ((position = text.find(token, position)) != std::string::npos) {
        const std::string replacement = std::string(color) + std::string(token) + "\033[0m";
        text.replace(position, token.size(), replacement);
        position += replacement.size();
    }
    return text;
}

void printBuildError(std::string_view message) {
    std::cerr << (diagnosticColorEnabled() ? "\033[1;31merror:\033[0m " : "error: ")
              << message << '\n';
}

void printFrontendOnlyLlvmRejection() {
    const bool color = diagnosticColorEnabled();
    std::cerr << (color ? "\033[1;31merror:\033[0m " : "error: ")
              << "'claw llvm' is unavailable: this claw binary is a "
                 "frontend-only build without LLVM, and LLVM IR "
                 "inspection uses the direct builder\n"
              << (color ? "\033[36m = help:\033[0m " : " = help: ")
              << "rebuild Claw with LLVM SDK 23.1.3 (the CMake default, "
                 "via CLAW_LLVM_CONFIG); check/fmt/doc and hir/mir/lir "
                 "inspection still work in this frontend-only build\n";
}

void printFrontendOnlyBuildRejection() {
    // Frontend-only (CLAW_WITHOUT_LLVM=ON) variant: no native backend
    // is included, so build/run are rejected early and honestly,
    // before progress or semantic analysis. Check, fmt, doc and
    // hir/mir/lir inspection keep working in this build.
    const bool color = diagnosticColorEnabled();
    std::cerr << (color ? "\033[1;31merror:\033[0m " : "error: ")
              << "native backend 'llvm-direct-lld"
              << "' is unavailable: this claw binary is a frontend-only "
                 "build without LLVM and cannot build or run native "
                 "executables\n"
              << (color ? "\033[36m = help:\033[0m " : " = help: ")
              << "rebuild Claw with LLVM SDK 23.1.3 (the CMake default, "
                 "via CLAW_LLVM_CONFIG) to use the only backend, "
                 "'llvm-direct-lld' (no external clang); "
                 "check/fmt/doc and hir/mir/lir inspection still work "
                 "in this frontend-only build\n";
}

void printBuildFailure(std::string_view name) {
    printBuildError("build failed for `" + std::string(name) + "`");
}

std::string renderDocumentation(const claw::frontend::ModuleDecl& module) {
    std::ostringstream output;
    bool wroteItem = false;
    for (const auto& decl : module.declarations) {
        if (!decl || !decl->isShared || !decl->documentation.has_value()) {
            continue;
        }

        std::string name;
        if (const auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get())) {
            name = fn->name;
        } else if (const auto* shape = dynamic_cast<const claw::frontend::ShapeDecl*>(decl.get())) {
            name = shape->name;
        } else if (const auto* choice = dynamic_cast<const claw::frontend::ChoiceDecl*>(decl.get())) {
            name = choice->name;
        } else if (const auto* contract = dynamic_cast<const claw::frontend::ContractDecl*>(decl.get())) {
            name = contract->name;
        } else {
            continue;
        }

        if (wroteItem) {
            output << '\n';
        }
        output << "# " << name << "\n\n" << *decl->documentation << '\n';
        wroteItem = true;
    }
    return output.str();
}

} // namespace driver_detail

} // namespace claw::driver
