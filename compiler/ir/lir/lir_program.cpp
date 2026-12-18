#include "ir/lir/lir_internal.h"

#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace claw::frontend {

using namespace lir_detail;

LirProgram buildLirProgram(const OirProgram& program) {
    LirProgram lowered;
    lowered.entryRealm = program.entryRealm;
    lowered.entrySymbol = program.entrySymbol;

    const auto knownFunctions = collectKnownFunctions(program);
    lowered.realms.reserve(program.realms.size());
    for (const auto& realm : program.realms) {
        LirRealm loweredRealm;
        loweredRealm.name = realm.name;
        loweredRealm.decls.reserve(realm.decls.size());
        for (const auto& decl : realm.decls) {
            std::visit(Overloaded{
                [&](const OirFunction& fn) {
                    loweredRealm.decls.push_back(lowerFunction(fn, knownFunctions));
                },
                [&](const OirShape& shape) {
                    LirShape loweredShape;
                    loweredShape.name = shape.name;
                    loweredShape.isViewShape = shape.isViewShape;
                    loweredShape.scopeParamName = shape.scopeParamName;
                    loweredShape.typeParams = shape.typeParams;
                    loweredShape.linkage = shape.linkage;
                    loweredShape.layout = shape.layout;
                    loweredShape.fields.reserve(shape.fields.size());
                    for (const auto& field : shape.fields) {
                        loweredShape.fields.push_back(LirShapeField{field.name, field.type});
                    }
                    loweredRealm.decls.push_back(std::move(loweredShape));
                },
                [&](const OirChoice& choice) {
                    LirChoice loweredChoice;
                    loweredChoice.name = choice.name;
                    loweredChoice.typeParams = choice.typeParams;
                    loweredChoice.linkage = choice.linkage;
                    loweredChoice.layout = choice.layout;
                    loweredChoice.cases.reserve(choice.cases.size());
                    for (const auto& item : choice.cases) {
                        loweredChoice.cases.push_back(LirChoiceCase{item.name, item.payloadTypes});
                    }
                    loweredRealm.decls.push_back(std::move(loweredChoice));
                },
                [&](const OirStatic& stat) {
                    LirStatic loweredStatic;
                    loweredStatic.name = stat.name;
                    loweredStatic.type = stat.type;
                    loweredStatic.value = stat.value;
                    loweredStatic.passKind = stat.passKind;
                    loweredStatic.link = stat.link;
                    loweredRealm.decls.push_back(std::move(loweredStatic));
                }
            }, decl);
        }
        lowered.realms.push_back(std::move(loweredRealm));
    }

    return lowered;
}

LirProgram buildLirProgram(std::string_view entryRealm, const std::vector<OirUnitView>& units) {
    return buildLirProgram(buildOirProgram(entryRealm, units));
}

std::string emitLirProgram(const OirProgram& program) {
    return formatLirProgram(buildLirProgram(program));
}

std::string emitLirProgram(std::string_view entryRealm, const std::vector<OirUnitView>& units) {
    return formatLirProgram(buildLirProgram(entryRealm, units));
}

} // namespace claw::frontend
