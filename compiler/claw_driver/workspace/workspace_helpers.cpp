#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"

#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

namespace workspace_detail {

ResolvedType makePlainResolvedType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Plain;
    return type;
}

bool hasLowercaseInitial(const std::string& name) {
    return !name.empty() && std::islower(static_cast<unsigned char>(name.front())) != 0;
}

bool hasUppercaseInitial(const std::string& name) {
    return !name.empty() && std::isupper(static_cast<unsigned char>(name.front())) != 0;
}

TypeCatalog buildExportTypeCatalog(const LoadedUnit& unit) {
    TypeCatalog catalog;

    for (const auto& binding : unit.importedBindings) {
        if (binding.kind == SymbolKind::Shape) {
            if (binding.shapeInfo.has_value() && binding.shapeInfo->isViewShape) {
                catalog.registerViewShapeName(binding.name, binding.shapeInfo->scopeParamName);
            } else {
                catalog.registerShapeName(
                    binding.name,
                    binding.shapeInfo.has_value()
                        ? std::optional<size_t>(binding.shapeInfo->typeParams.size())
                        : std::nullopt);
            }
        } else if (binding.kind == SymbolKind::Choice) {
            catalog.registerChoiceName(
                binding.name,
                binding.choiceInfo.has_value()
                    ? std::optional<size_t>(binding.choiceInfo->typeParams.size())
                    : std::nullopt);
        }
        catalog.registerNominalIdentity(binding.name, binding.nominalIdentity);
    }

    if (!unit.ast) {
        return catalog;
    }

    for (const auto& decl : unit.ast->declarations) {
        if (auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            if (!shape->isShared) {
                continue;
            }
            if (shape->isViewShape) {
                catalog.registerViewShapeName(shape->name, shape->scopeParamName);
            } else {
                catalog.registerShapeName(shape->name, shape->typeParams.size());
            }
            catalog.registerNominalIdentity(shape->name, nominalTypeIdentity(unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>"), shape->name));
        } else if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            if (!choice->isShared) {
                continue;
            }
            catalog.registerChoiceName(choice->name, choice->typeParams.size());
            if (!isBuiltinChoiceTemplateDecl(*choice)) {
                catalog.registerNominalIdentity(choice->name, nominalTypeIdentity(unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>"), choice->name));
            }
        }
    }

    return catalog;
}

void attachDiagnosticPath(std::vector<Diagnostic>* diagnostics, const std::filesystem::path& path) {
    if (!diagnostics) {
        return;
    }

    for (auto& diagnostic : *diagnostics) {
        if (diagnostic.path.empty()) {
            diagnostic.path = path.string();
        }
    }
}

} // namespace workspace_detail

} // namespace claw::workspace
