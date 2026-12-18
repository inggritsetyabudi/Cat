#pragma once

// Helper internal driver, dipakai bersama file driver/*.cpp.
#include "frontend/ast/ast.h"
#include "semantic/type_checking/sema.h"
#include "frontend/diagnostics/diagnostics.h"
#include "driver/native_build.h"
#include "driver/workspace/workspace.h"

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
        advance(); // Native linking has now returned successfully.
        render();
        beforeMessage();
        finished_ = true;
    }

    void fail(std::string_view) {
        beforeMessage();
        finished_ = true;
    }

private:
    static constexpr std::array<std::string_view, 6> kStages = {
        "Resolving", "Checking", "Ownership", "Lowering", "Emitting", "Linking"};

    std::string styled(std::string_view text, std::string_view ansi) const {
        if (!color_) return std::string(text);
        return std::string("\033[") + std::string(ansi) + "m" + std::string(text) + "\033[0m";
    }

    void render() {
        constexpr size_t width = 20;
        const size_t filled = width * completed_ / total_;
        const std::string bar = "[" + std::string(filled, '/') + std::string(width - filled, ':') + "]";
        const std::string counter = std::to_string(completed_) + "/" + std::to_string(total_);
        const auto label = kStages[static_cast<size_t>(activeStage_)];
        const std::string plain = bar + " " + counter + " " + std::string(label) + " " + context_;
        if (terminal_ && lineOpen_) std::cerr << '\r';
        std::cerr << styled(bar, "36") << " " << styled(counter, "2") << " "
                  << styled(label, "1") << " " << styled(context_, "2");
        if (terminal_) {
            if (lastWidth_ > plain.size()) std::cerr << std::string(lastWidth_ - plain.size(), ' ');
            lastWidth_ = plain.size();
            lineOpen_ = true;
        } else {
            std::cerr << '\n';
        }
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
};

std::string colorizeDiagnosticToken(std::string text, std::string_view token, std::string_view color);

void printBuildError(std::string_view message);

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

const claw::frontend::FnDecl* findDeclaredMain(const claw::frontend::RealmDecl* realm);

size_t countDeclaredMains(const claw::frontend::RealmDecl* realm);

bool containsMainCallExpr(const claw::frontend::Expr* expr);

const claw::frontend::AstNode* findMainCallNode(const claw::frontend::Stmt* stmt);

void validateMainDeclarations(const claw::workspace::LoadedProject& project);

void validateMainCalls(const claw::workspace::LoadedProject& project);

std::vector<claw::frontend::Diagnostic> collectProjectWarnings(
    const claw::workspace::LoadedProject& project);

void neutralizeRootEntrySharedDecls(claw::workspace::LoadedProject& project);

void validateEntryPoint(
    const claw::workspace::LoadedProject& project,
    const claw::frontend::SemanticAnalyzer& sema,
    bool requireEntry);

std::string renderDocumentation(const claw::frontend::RealmDecl& realm);

void printUsage(bool toStderr = false);

std::string canonicalizeCommand(std::string_view rawCommand);

std::string buildUnitContext(const claw::workspace::LoadedProject& project,
                             const claw::workspace::LoadedUnit& unit,
                             std::string_view projectName);

} // namespace driver_detail

} // namespace claw::driver
