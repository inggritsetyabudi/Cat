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
bool standardOutputIsTerminal();
// Color decision for one destination stream: that stream is a TTY,
// NO_COLOR is unset, and TERM names a color terminal (unset, empty,
// and "dumb" are plain; Windows is always plain). Help printed to
// stdout and usage errors printed to stderr each follow their own
// stream.
bool streamColorEnabled(bool toStderr);
bool diagnosticColorEnabled();

class BuildProgress {
public:
    explicit BuildProgress(bool enabled)
        : enabled_(enabled),
          // The animated line rewrites itself with CR + ESC[K, so it
          // runs only on a color-capable terminal. A pipe, NO_COLOR,
          // or TERM unset/empty/dumb gets no escape bytes; the plain
          // Completed/Running summary lines still print.
          terminal_(enabled && diagnosticColorEnabled()),
          color_(enabled && diagnosticColorEnabled()) {}

    void setContext(std::string context) { context_ = std::move(context); }
    // The package name/version and the step total are only
    // known once the project is loaded, after begin(). The
    // first render waits for both, so the line never paints
    // a placeholder name or a guessed total that the real
    // values then overwrite; a failure before the project
    // loads prints no progress line at all.
    void setPackage(std::string name, std::string version) {
        package_ = std::move(name);
        version_ = std::move(version);
        packageKnown_ = true;
        renderInitial();
    }
    // The counted steps are real work, each counted only after
    // it returns: resolving (1), checking and checking ownership
    // per unit (2 per unit), then lowering, generating code, and
    // linking (3). The driver sets the total to 2 * units + 4
    // once the project is loaded; the last of those steps is
    // counted by completeFinalStep() below.
    void setTotal(size_t total) {
        total_ = total;
        totalKnown_ = true;
        renderInitial();
    }

    void begin() {
        if (enabled_ && !started_) {
            started_ = true;
            renderInitial();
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

    // Count and show the final step, closing the progress line
    // at the full counter. The caller calls this only after the
    // last counted work (linking and the auxiliary publish after
    // it) has returned successfully, never on a failure path:
    // the full counter is earned by that work finishing, not
    // painted over an unfinished step. The rendered full line
    // stays on screen, so every continuation line (warnings,
    // Completed, Output/Running) lands below a completed
    // progress bar instead of below one stopped short of full.
    void completeFinalStep() {
        if (!enabled_ || finished_ || finalStepCounted_) return;
        finalStepCounted_ = true;
        advance();
        if (terminal_) {
            render();
            std::cerr << '\n';
            lineOpen_ = false;
            lastWidth_ = 0;
            std::cerr.flush();
        }
    }

    void succeed() {
        if (!enabled_ || finished_) return;
        // Completed never precedes the full progress line, even
        // if a caller reaches succeed() without closing the
        // progress first.
        completeFinalStep();
        if (terminal_ && packageKnown_) {
            std::cerr << styled("Completed", "32") << " " << styled(package_, "1")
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

    void renderInitial() {
        if (started_ && packageKnown_ && totalKnown_ &&
            !initialRendered_) {
            initialRendered_ = true;
            render();
        }
    }

    void render() {
        if (!terminal_ || !packageKnown_ || !totalKnown_) {
            return; // Non-interactive, or identity not known yet.
        }
        // An identical consecutive render (the driver enters
        // Checking once for the project and again for its
        // first unit at the same counter) paints nothing new:
        // each pass name appears once per counted step.
        if (lineOpen_ && renderedStage_ == activeStage_ &&
            renderedCompleted_ == completed_ &&
            renderedTotal_ == total_) {
            return;
        }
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
        renderedStage_ = activeStage_;
        renderedCompleted_ = completed_;
        renderedTotal_ = total_;
        std::cerr.flush();
    }

    bool enabled_ = false;
    bool terminal_ = false;
    bool color_ = false;
    bool started_ = false;
    bool finished_ = false;
    bool finalStepCounted_ = false;
    bool lineOpen_ = false;
    bool packageKnown_ = false;
    bool totalKnown_ = false;
    bool initialRendered_ = false;
    size_t completed_ = 0;
    size_t total_ = 0; // Set from the unit count after resolution.
    size_t lastWidth_ = 0;
    claw::driver::NativeBuildStage activeStage_ = claw::driver::NativeBuildStage::Resolving;
    claw::driver::NativeBuildStage renderedStage_ = claw::driver::NativeBuildStage::Resolving;
    size_t renderedCompleted_ = 0;
    size_t renderedTotal_ = 0;
    std::string context_;
    std::string package_;
    std::string version_;
};

std::string colorizeDiagnosticToken(std::string text, std::string_view token, std::string_view color);

void printBuildError(std::string_view message);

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

// Rendered `claw doc` Markdown plus the share-item counts the
// never-silent empty-result explanation reports. Counts cover
// the documented module's own share declarations (share
// methods of a share shape/choice included) and its
// `share import` re-exports alike.
struct DocumentationResult {
    std::string markdown;
    size_t shareTotal = 0;
    size_t shareUndocumented = 0;
};

// Document one loaded module: its documented share
// declarations -- a share shape/choice with its inherent
// share methods and their signatures under its heading --
// and, for a library gate, the items it re-exports with
// `share import`, rendered with the `///` written at their
// origin (carried on the imported bindings). Source order is
// preserved across both forms.
DocumentationResult renderDocumentation(
    const claw::frontend::ModuleDecl& module,
    const std::vector<claw::frontend::ImportedBinding>&
        importedBindings);

// `claw ast [--json] [input] [output]` (driver_ast.cpp): the
// parse-stage inspection dump. Colored text only on a color
// terminal stdout; pipe/NO_COLOR/dumb TERM, --json, and an
// [output] file are always plain. The output file may replace
// the regular file it names, never a source/input file.
int runAstCommand(const claw::workspace::LoadedProject& project,
                  bool json, const std::string& outputArg,
                  const std::string& diagnosticPath,
                  const std::string& source);

void printUsage(bool toStderr = false);

// Per-command help (`claw <command> --help`, `claw help <command>`),
// same palette and stream rules as printUsage.
void printCommandHelp(std::string_view topic, bool toStderr = false);

// Canonical help topic for a raw command word (aliases resolve to
// their command), or empty when the word is not a command.
std::string helpTopicForCommand(std::string_view rawCommand);

// Closest command name for a typo, or empty when nothing is near.
std::string suggestCommand(std::string_view rawCommand);

// Colored-or-plain CLI error/help prefixes for stderr usage errors,
// following the stderr stream's color decision.
std::string cliErrorPrefix();
std::string cliHelpPrefix();

// `claw clean` / `claw init` (driver_cli.cpp): the project-folder
// commands, with their root-safety and all-or-nothing contracts.
int runCleanCommand(int argc, char** argv);
int runInitCommand(int argc, char** argv);

std::string canonicalizeCommand(std::string_view rawCommand);

std::string buildUnitContext(const claw::workspace::LoadedProject& project,
                             const claw::workspace::LoadedUnit& unit,
                             std::string_view projectName);

// `claw run`: execute the just-built program directly (no shell,
// so path metacharacters are literal), inheriting claw's stdio,
// and forward its exit status exactly; a program killed by a
// signal kills claw by the same signal. See driver_run.cpp.
int runBuiltProgram(const std::filesystem::path& program);

} // namespace driver_detail

} // namespace claw::driver
