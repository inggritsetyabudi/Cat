#include "claw_ir/lir/lir_internal.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace claw::frontend {

using namespace lir_detail;

LirProgram buildLirProgram(const MirProgram& program) {
    // Pipeline gate (ratified design decision contract: main ownership checks belong in
    // MIR): structural validation + drop-state dataflow over the CFG
    // run on every program that reaches lowering. Definite findings
    // are compiler bugs and stop the build here; notes never block.
    mir_analysis::enforceMirCheck(program);
    LirProgram lowered;
    lowered.entryModule = program.entryModule;
    lowered.entrySymbol = program.entrySymbol;

    const auto knownFunctions = collectKnownFunctions(program);
    lowered.modules.reserve(program.modules.size());
    for (const auto& module : program.modules) {
        LirModule loweredModule;
        loweredModule.name = module.name;
        loweredModule.decls.reserve(module.decls.size());
        for (const auto& decl : module.decls) {
            std::visit(Overloaded{
                [&](const MirFunction& fn) {
                    loweredModule.decls.push_back(lowerFunction(fn, knownFunctions));
                },
                [&](const MirShape& shape) {
                    LirShape loweredShape;
                    loweredShape.name = shape.name;
                    loweredShape.isViewShape = shape.isViewShape;
                    loweredShape.scopeParamName = shape.scopeParamName;
                    loweredShape.typeParams = shape.typeParams;
                    loweredShape.derivedContracts = shape.derivedContracts;
                    loweredShape.sendFact = shape.sendFact;
                    loweredShape.syncFact = shape.syncFact;
                    loweredShape.linkage = shape.linkage;
                    loweredShape.layout = shape.layout;
                    loweredShape.fields.reserve(shape.fields.size());
                    for (const auto& field : shape.fields) {
                        loweredShape.fields.push_back(LirShapeField{field.name, field.type});
                    }
                    loweredModule.decls.push_back(std::move(loweredShape));
                },
                [&](const MirChoice& choice) {
                    LirChoice loweredChoice;
                    loweredChoice.name = choice.name;
                    loweredChoice.typeParams = choice.typeParams;
                    loweredChoice.derivedContracts = choice.derivedContracts;
                    loweredChoice.sendFact = choice.sendFact;
                    loweredChoice.syncFact = choice.syncFact;
                    loweredChoice.linkage = choice.linkage;
                    loweredChoice.layout = choice.layout;
                    loweredChoice.cases.reserve(choice.cases.size());
                    for (const auto& item : choice.cases) {
                        loweredChoice.cases.push_back(LirChoiceCase{item.name, item.payloadTypes});
                    }
                    loweredModule.decls.push_back(std::move(loweredChoice));
                },
                [&](const MirStatic& stat) {
                    LirStatic loweredStatic;
                    loweredStatic.name = stat.name;
                    loweredStatic.type = stat.type;
                    loweredStatic.value = stat.value;
                    loweredStatic.passKind = stat.passKind;
                    loweredStatic.link = stat.link;
                    loweredModule.decls.push_back(std::move(loweredStatic));
                }
            }, decl);
        }
        lowered.modules.push_back(std::move(loweredModule));
    }

    return lowered;
}

LirProgram buildLirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units) {
    return buildLirProgram(buildMirProgram(entryModule, units));
}

std::string emitLirProgram(const MirProgram& program) {
    return formatLirProgram(buildLirProgram(program));
}

std::string emitLirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units) {
    return formatLirProgram(buildLirProgram(entryModule, units));
}

} // namespace claw::frontend
