#pragma once

#include <algorithm>
#include <cctype>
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

// Did-you-mean for a misspelled name (variable, method, module
// member, import item): the closest candidate within edit
// distance 2, or differing only by case. Empty when nothing is
// close. Deterministic regardless of candidate order: sorted
// first, then smallest distance wins.
inline std::string closestNameSuggestion(
    std::vector<std::string> candidates, const std::string& name) {
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(
        std::unique(candidates.begin(), candidates.end()),
        candidates.end());
    const auto lower = [](const std::string& text) {
        std::string out = text;
        for (char& ch : out) {
            ch = static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch)));
        }
        return out;
    };
    const std::string loweredName = lower(name);
    std::string best;
    size_t bestDistance = 3; // suggest only within edit distance 2
    for (const std::string& candidate : candidates) {
        if (candidate.empty() || candidate == name) continue;
        if (lower(candidate) == loweredName) return candidate;
        std::vector<size_t> row(candidate.size() + 1);
        for (size_t j = 0; j <= candidate.size(); ++j) row[j] = j;
        for (size_t i = 1; i <= name.size(); ++i) {
            size_t diagonal = row[0];
            row[0] = i;
            for (size_t j = 1; j <= candidate.size(); ++j) {
                const size_t above = row[j];
                row[j] = std::min(
                    {row[j] + 1, row[j - 1] + 1,
                     diagonal + (name[i - 1] == candidate[j - 1] ? 0 : 1)});
                diagonal = above;
            }
        }
        if (row[candidate.size()] < bestDistance) {
            bestDistance = row[candidate.size()];
            best = candidate;
        }
    }
    return best;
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