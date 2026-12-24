#pragma once

#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace claw::frontend {

struct SourceSpan {
    size_t line = 0;
    size_t column = 0;
    size_t length = 1;

    bool isValid() const;
};

// The precise token span when the parser recorded one (a declaration
// name, a member name, an import item), else the enclosing node's
// span. Synthetic nodes carry no name span, so diagnostics about
// them keep the node span instead of losing their location.
inline SourceSpan spanOr(SourceSpan primary, SourceSpan fallback) {
    return primary.isValid() ? primary : fallback;
}

struct DiagnosticLabel {
    SourceSpan span;
    std::string label;
    std::string path;
};

enum class DiagnosticSeverity {
    Error,
    Warning,
};

struct Diagnostic {
    DiagnosticSeverity severity = DiagnosticSeverity::Error;
    std::string stage;
    std::string message;
    SourceSpan span;
    std::string path;
    std::string primaryLabel;
    std::vector<DiagnosticLabel> secondaryLabels;
    // Explicit stable CATxxxx code, set by the reporting site when
    // the stage alone does not determine it (the CAT01xx semantic
    // taxonomy). Empty means: derive the code from the stage.
    std::string code;

    Diagnostic() = default;
    Diagnostic(
        std::string stage,
        std::string message,
        SourceSpan span = {},
        std::string path = {},
        DiagnosticSeverity severity = DiagnosticSeverity::Error,
        std::string primaryLabel = {},
        std::vector<DiagnosticLabel> secondaryLabels = {},
        std::string code = {})
        : severity(severity),
          stage(std::move(stage)),
          message(std::move(message)),
          span(span),
          path(std::move(path)),
          primaryLabel(std::move(primaryLabel)),
          secondaryLabels(std::move(secondaryLabels)),
          code(std::move(code)) {}
};

class DiagnosticError final : public std::exception {
public:
    DiagnosticError(std::string summary, std::vector<Diagnostic> diagnostics);

    const char* what() const noexcept override;
    const std::vector<Diagnostic>& diagnostics() const;

private:
    std::string summary_;
    std::vector<Diagnostic> diagnostics_;
};

// At most this many diagnostics are printed for one run; the rest
// are summarized by suppressedDiagnosticsNote. A damaged file can
// otherwise produce thousands of diagnostics, each echoing its
// source line, and flood the terminal with megabytes of output.
inline constexpr size_t kMaxPrintedDiagnostics = 100;
std::string suppressedDiagnosticsNote(size_t suppressed, bool anyError);

std::string formatDiagnostic(
    const Diagnostic& diagnostic,
    std::string_view path,
    std::string_view source);
std::string formatBuildDiagnostic(
    const Diagnostic& diagnostic,
    std::string_view path,
    std::string_view source);
std::string formatDiagnostics(
    const std::vector<Diagnostic>& diagnostics,
    std::string_view path,
    std::string_view source);

} // namespace claw::frontend