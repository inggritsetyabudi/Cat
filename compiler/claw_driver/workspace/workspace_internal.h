#pragma once

// Helper internal workspace, dipakai bersama file workspace/*.cpp.
#include "claw_driver/workspace/workspace.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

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
