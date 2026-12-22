#pragma once

// Helper internal driver, dipakai bersama file driver/*.cpp.
#include "claw_frontend/ast/ast.h"
#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/native_build.h"
#include "claw_driver/workspace/workspace.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace claw::driver {

namespace driver_detail {

bool standardErrorIsTerminal();
bool diagnosticColorEnabled();

class BuildProgress {
public:
    explicit BuildProgress(bool enabled)
        : enabled_(enabled), terminal_(enabled && standardErrorIsTerminal()),
          color_(enabled && diagnosticColorEnabled()) {}

    void setContext(std::string context) { context_ = std::move(context); }
    void setPackage(std::string name, std::string version) { package_ = std::move(name); version_ = std::move(version); }
    void setTotal(size_t total) { total_ = total; }

    void begin() {
        if (enabled_ && !started_) {
            started_ = true;
            render();
        }
    }

    // A completed task is counted only after its work returned successfully.
    void advance() {
        if (enabled_ && completed_ < total_) ++completed_;
    }

    void beforeMessage() {
        if (enabled_ && terminal_ && lineOpen_) {
            std::cerr << '\n';
            lineOpen_ = false;
            lastWidth_ = 0;
        }
    }

    void stage(claw::driver::NativeBuildStage stage) {
        if (!enabled_) return;
        if (activeStage_ >= claw::driver::NativeBuildStage::Lowering && stage > activeStage_) {
            advance();
        }
        activeStage_ = stage;
        render();
    }

    void succeed() {
        if (!enabled_ || finished_) return;
        advance();
        if (terminal_) {
            std::cerr << "\r\033[K" << styled("Completed", "32") << " " << styled(package_, "1")
                      << " " << styled("v" + version_, "2") << "\n";
            lineOpen_ = false;
        }
        finished_ = true;
    }

    void fail(std::string_view) {
        beforeMessage();
        finished_ = true;
    }

private:
    static constexpr std::array<std::string_view, 6> kStages = {
        "Resolving", "Checking", "Checking ownership", "Preparing", "Generating code", "Linking"};

    std::string styled(std::string_view text, std::string_view ansi) const {
        if (!color_) return std::string(text);
        return std::string("\033[") + std::string(ansi) + "m" + std::string(text) + "\033[0m";
    }

    void render() {
        if (!terminal_) return; // Non-interactive: no animation.
        constexpr size_t width = 20;
        const size_t filled = total_ ? width * completed_ / total_ : width;
        const bool done = completed_ >= total_;
        const std::string bar = "[" + std::string(filled, '=') + (filled < width ? ">" : "") +
            std::string(width > filled ? width - filled - (filled < width ? 1 : 0) : 0, ' ') + "]";
        const auto pass = kStages[static_cast<size_t>(activeStage_)];
        const std::string counter = "[" + std::to_string(completed_) + "/" + std::to_string(total_) + "]";
        std::cerr << "\r\033[K" << styled("Building", "36") << " " << styled(package_, "1;37")
                  << " " << styled("v" + version_, "2") << " " << styled(bar, done ? "32" : "36")
                  << " " << styled(pass, "33") << " " << styled(counter, "2");
        lineOpen_ = true;
        std::cerr.flush();
    }

    bool enabled_ = false;
    bool terminal_ = false;
    bool color_ = false;
    bool started_ = false;
    bool finished_ = false;
    bool lineOpen_ = false;
    size_t completed_ = 0;
    size_t total_ = 6; // The module count is known after resolution.
    size_t lastWidth_ = 0;
    claw::driver::NativeBuildStage activeStage_ = claw::driver::NativeBuildStage::Resolving;
    std::string context_;
    std::string package_ = "app";
    std::string version_ = "0.1.0";
};

std::string colorizeDiagnosticToken(std::string text, std::string_view token, std::string_view color);

void printBuildError(std::string_view message);

// CAT0302: coded retirement error when a retired
// --native-backend token (clang, llvm-direct, llvm-object) is
// explicitly selected. Tokens are recognized only to reject them;
// printed by the driver (no source span). See driver_output.cpp.
void printRetiredBackendError(std::string_view token);

// Retired emit-llvm alias: named rejection with a hint to claw llvm.
void printRetiredEmitLlvmError();

// Frontend-only (no-LLVM) build/run rejection, printed early after
// command-line parsing, before progress or semantic analysis.
void printFrontendOnlyBuildRejection();

// Frontend-only claw llvm rejection: IR inspection needs the direct
// builder, which the frontend-only variant does not include.
void printFrontendOnlyLlvmRejection();

void printBuildFailure(std::string_view name);

std::string maybeConvertMsysPath(std::string_view rawPath);

std::filesystem::path resolveOutputPath(std::string_view rawPath);

std::vector<std::filesystem::path> buildCandidatePaths(const std::string& rawPath);

bool isMissingPathError(const std::error_code& ec);

std::string describePathKind(const std::filesystem::path& path);

bool resolveInputPath(
    const std::string& rawPath,
    std::filesystem::path* resolvedPath,
    std::vector<std::filesystem::path>* triedPaths);

void printOpenFailure(const std::string& rawPath, const std::vector<std::filesystem::path>& triedPaths);

std::string readFileBestEffort(const std::string& path);

std::string formatDiagnosticsWithSources(
    const std::vector<claw::frontend::Diagnostic>& diagnostics,
    std::string_view fallbackPath,
    std::string_view fallbackSource,
    bool compact = false);

std::vector<claw::frontend::Diagnostic> attachPath(
    std::vector<claw::frontend::Diagnostic> diagnostics,
    const std::filesystem::path& path);

bool isRootMainEntryUnit(
    const claw::workspace::LoadedProject& project,
    const claw::workspace::LoadedUnit& unit);

const claw::frontend::FnDecl* findDeclaredMain(const claw::frontend::ModuleDecl* module);

size_t countDeclaredMains(const claw::frontend::ModuleDecl* module);

bool containsMainCallExpr(const claw::frontend::Expr* expr);

const claw::frontend::AstNode* findMainCallNode(const claw::frontend::Stmt* stmt);

void validateMainDeclarations(const claw::workspace::LoadedProject& project);

void validateMainCalls(const claw::workspace::LoadedProject& project);

std::vector<claw::frontend::Diagnostic> collectProjectWarnings(
    const claw::workspace::LoadedProject& project);

// CAT0301 dead-code warnings for every loaded unit (see
// driver_dead_code.cpp for the exact, conservative scope).
std::vector<claw::frontend::Diagnostic> collectDeadCodeWarnings(
    const claw::workspace::LoadedProject& project);

// CAT0301 unused private declaration warnings for one loaded
// unit (see driver_dead_code_decls.cpp for the reachability
// graph and its false-positive guards).
std::vector<claw::frontend::Diagnostic> collectDeadDeclWarnings(
    const claw::workspace::LoadedUnit& unit);

// CAT0301 unused-import warnings for one loaded unit (see
// driver_dead_code_imports.cpp for the false-positive guards).
std::vector<claw::frontend::Diagnostic> collectUnusedImportWarnings(
    const claw::workspace::LoadedUnit& unit);

void neutralizeRootEntrySharedDecls(claw::workspace::LoadedProject& project);

void validateEntryPoint(
    const claw::workspace::LoadedProject& project,
    const claw::frontend::SemanticAnalyzer& sema,
    bool requireEntry);

std::string renderDocumentation(const claw::frontend::ModuleDecl& module);

void printUsage(bool toStderr = false);

std::string canonicalizeCommand(std::string_view rawCommand);

std::string buildUnitContext(const claw::workspace::LoadedProject& project,
                             const claw::workspace::LoadedUnit& unit,
                             std::string_view projectName);

} // namespace driver_detail

} // namespace claw::driver
