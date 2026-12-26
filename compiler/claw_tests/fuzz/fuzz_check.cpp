// Coverage-guided fuzz harness for the Cat frontend (libFuzzer).
//
// One input is one single-file Cat source, driven through the same
// stages `claw check` runs for a single unit, plus LIR lowering:
// lex -> parse -> semantic analysis -> ownership -> MIR build and
// the MIR check gate -> LIR build. Native codegen is deliberately
// out of scope: it needs the LLVM backend and per-input process
// state (LLD), while every stage here is a pure function of the
// source bytes, so an input that crashes reproduces standalone:
//
//   claw-fuzz-check <artifact-file>
//
// The only expected rejection channel is DiagnosticError (the coded
// CAT diagnostic path). Any other exception, sanitizer report,
// abort, or hang is a finding: it propagates out of
// LLVMFuzzerTestOneInput and libFuzzer saves the input as an
// artifact. Do not widen the catch to make a campaign green; fix
// the root cause or record the artifact in corpus/ (see README.md).
//
// Built only with -DCLAW_BUILD_FUZZ_HARNESS=ON in a dedicated build
// directory (the frontend library is instrumented in that build);
// the product and no-LLVM builds never compile this file. The gate
// form is run_coverage_fuzz_gate.py: fixed seed, fixed run count,
// seed corpus generated deterministically from the property gate's
// structured valid sources, so a gate failure reproduces from the
// recorded seed plus the saved artifact.

#include "claw_frontend/diagnostics/compiler_stack.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"
#include "claw_ir/lir/lir.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"
#include "claw_ownership/ownership.h"
#include "claw_semantic/type_checking/sema.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace {

int runOneInput(const std::uint8_t* data, std::size_t size) {
    // The gate driver caps -max_len well below this; the guard keeps
    // a hand-run campaign from spending its budget on inputs the
    // property gate's mutation sizes never produce (multi-megabyte
    // sources are the robustness suite's slice, not this harness).
    if (size > 256 * 1024) {
        return 0;
    }
    const std::string_view source(
        reinterpret_cast<const char*>(data), size);
    try {
        claw::frontend::Lexer lexer(source);
        claw::frontend::Parser parser(lexer.tokenize());
        auto module = parser.parseFile();
        if (!module) {
            return 0;
        }
        claw::frontend::SemanticAnalyzer sema;
        sema.analyze(module.get());
        claw::frontend::OwnershipChecker ownership;
        ownership.check(module.get(), sema);
        const std::vector<claw::frontend::MirUnitView> units{
            claw::frontend::MirUnitView{module.get(), &sema,
                                        &ownership.result(),
                                        "fuzz.cat"}};
        const auto program = claw::frontend::buildMirProgram(
            module->name, units);
        claw::frontend::mir_analysis::enforceMirCheck(program);
        // LIR lowering is past `claw check` but still a pure
        // frontend function; an accepted program that crashes
        // lowering is exactly the class the property gate's
        // accepted-mutant builds sample, here coverage-guided.
        const auto lir = claw::frontend::buildLirProgram(program);
        (void)lir;
    } catch (const claw::frontend::DiagnosticError&) {
        // Coded rejection: the expected outcome for most mutated
        // inputs. Nothing is printed; diagnostic formatting is
        // covered by the diagnostic-quality suite, and printing
        // here would drown the campaign output.
    }
    return 0;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    // Same provisioned stack as the driver: the parser depth
    // guards bound recursion, and the harness must accept
    // exactly what `claw check` accepts at that depth in an
    // instrumented -O0 build, not segfault inside the guard.
    return claw::frontend::runWithCompilerStack(
        [data, size] { return runOneInput(data, size); });
}
