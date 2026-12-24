#pragma once

// Helper internal workspace, dipakai bersama file workspace/*.cpp.
#include "claw_driver/workspace/workspace.h"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace claw::frontend {
struct FnDecl;
}

namespace claw::workspace {

using namespace claw::frontend;

namespace workspace_detail {

ResolvedType makePlainResolvedType(const std::string& name);

bool hasLowercaseInitial(const std::string& name);

bool hasUppercaseInitial(const std::string& name);

TypeCatalog buildExportTypeCatalog(const LoadedUnit& unit);

void attachDiagnosticPath(std::vector<Diagnostic>* diagnostics, const std::filesystem::path& path);

bool containsRawAddressType(const ResolvedType& type);

bool requiresFfiStableBoundary(const DependencySpec& dependency, const DependencyFunctionContract& contract);

std::optional<TypeLayoutInfo> computeExternalBoundaryLayout(const ResolvedType& type);

bool isFfiStableBoundaryType(const ResolvedType& type);

void pushContractDiagnostic(
    std::vector<Diagnostic>* diagnostics,
    const std::filesystem::path& path,
    const std::string& dependencyRoot,
    const std::string& itemName,
    const std::string& message);

// Sibling callables of one defining module, for the export
// summary's borrow-provenance body walk. Methods are keyed
// `ImplType.method`: a same-named method on another type is a
// different callable and must never prove a call site.
struct BorrowSibling {
    const FnDecl* fn = nullptr;
    std::string implType;
};
using BorrowSiblingRegistry =
    std::unordered_map<std::string, std::vector<BorrowSibling>>;
// Local shape field types by shape name then field name, as
// (type head, element head), so `self.values.span()` knows
// the receiver is a Vec.
using BorrowShapeFields = std::unordered_map<
    std::string,
    std::unordered_map<std::string,
                       std::pair<std::string, std::string>>>;

// Fills an exported signature's borrow-return source: proven
// exactly from the defining body when the walk can, otherwise
// the conservative signature derivation.
void deriveExportedViewReturnSource(
    FunctionSignature& signature, const FnDecl* fn,
    const std::string& selfType,
    const std::unordered_set<std::string>& statics,
    const BorrowSiblingRegistry& methods,
    const BorrowSiblingRegistry& functions,
    const BorrowShapeFields& shapeFields);

bool canSourceViewReturnFromParam(const ResolvedType& returnType, const ResolvedType& paramType);

std::optional<FunctionSignature> parseDependencyFunctionSignature(
    const std::filesystem::path& configPath,
    const std::string& dependencyRoot,
    const std::string& itemName,
    const DependencySpec& dependency,
    const DependencyFunctionContract& contract,
    std::vector<Diagnostic>* diagnostics);

} // namespace workspace_detail

} // namespace claw::workspace
