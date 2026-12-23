#include "claw_frontend/diagnostics/diagnostics.h"

#include <algorithm>
#include <sstream>

namespace claw::frontend {

namespace {

std::string diagnosticCode(const Diagnostic& d) {
    // Stable CATxxxx codes by stage; message text stays tutor-style.
    if (d.stage == "lexer") return "CAT0001";
    if (d.stage == "parse") return "CAT0002";
    if (d.stage == "module") return "CAT0003";
    if (d.stage == "entry") return "CAT0004";
    if (d.stage == "ownership") {
        // A borrow-capture closure escape is a borrow conflict
        // (CAT0202, the code the MIR gate gives the same escape
        // at build), even though its tutor hint names the
        // `move` spelling that would make it legal.
        if (d.message.find("borrow-capture closure escapes") != std::string::npos) return "CAT0202";
        if (d.message.find("mov") != std::string::npos || d.message.find("Move") != std::string::npos) return "CAT0201";
        if (d.message.find("borrow") != std::string::npos) return "CAT0202";
        return "CAT0200";
    }
    if (d.stage == "semantic") return "CAT0006";
    if (d.stage == "doc") return "CAT0007";
    if (d.stage == "dead-code") return "CAT0301";
    // CAT0302 is the retired-backend error: --native-backend=clang,
    // =llvm-direct and =llvm-object are recognized only to reject
    // them. It has no source span, so the
    // driver prints it directly (printRetiredBackendError); the code
    // stays allocated here, in the 03xx family next to CAT0301, so
    // the registry stays in one place.
    if (d.stage == "retired-backend") return "CAT0302";
    // CAT0303 is the legacy claw.toml dependency-signature
    // deprecation (PRD section 22.6): signatures belong in
    // `foreign c` blocks in code, claw.toml keeps linking only.
    if (d.stage == "deprecated-config-signature") return "CAT0303";
    return "CAT0000";
}
std::string severityName(DiagnosticSeverity severity) {
    switch (severity) {
    case DiagnosticSeverity::Error:
        return "error";
    case DiagnosticSeverity::Warning:
        return "warning";
    }
    return "error";
}

std::string trimLineEnding(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
    }
    return std::string(line);
}

std::string lineAt(std::string_view source, size_t targetLine) {
    size_t currentLine = 1;
    size_t lineStart = 0;

    for (size_t i = 0; i <= source.size(); ++i) {
        if (i == source.size() || source[i] == '\n') {
            if (currentLine == targetLine) {
                return trimLineEnding(source.substr(lineStart, i - lineStart));
            }
            ++currentLine;
            lineStart = i + 1;
        }
    }

    return {};
}

std::string caretLine(const SourceSpan& span) {
    if (!span.isValid()) return {};
    const size_t padding = span.column > 0 ? span.column - 1 : 0;
    const size_t width = std::max<size_t>(1, span.length);
    return std::string(padding, ' ') + std::string(width, '^');
}

std::string clippedCaretLine(const SourceSpan& span, std::string_view line) {
    if (!span.isValid() || span.column > line.size() + 1) return {};
    const size_t padding = span.column - 1;
    const size_t available = line.size() >= padding ? line.size() - padding : 0;
    const size_t width = std::min(std::max<size_t>(1, span.length),
        std::max<size_t>(1, available));
    std::string prefix;
    for (size_t i = 0; i < padding; ++i) {
        prefix += line[i] == '\t' ? '\t' : ' ';
    }
    return prefix + std::string(width, '^');
}

} // namespace

bool SourceSpan::isValid() const {
    return line > 0 && column > 0;
}

DiagnosticError::DiagnosticError(std::string summary, std::vector<Diagnostic> diagnostics)
    : summary_(std::move(summary)), diagnostics_(std::move(diagnostics)) {}

const char* DiagnosticError::what() const noexcept {
    return summary_.c_str();
}

const std::vector<Diagnostic>& DiagnosticError::diagnostics() const {
    return diagnostics_;
}

std::string formatDiagnostic(
    const Diagnostic& diagnostic,
    std::string_view path,
    std::string_view source) {
    std::ostringstream out;
    const std::string effectivePath = diagnostic.path.empty() ? std::string(path) : diagnostic.path;

    out << severityName(diagnostic.severity) << "[" << diagnosticCode(diagnostic) << "]: ";
    std::string message = diagnostic.message;
    std::string help;
    if (const size_t pos = message.find(" Hint: "); pos != std::string::npos) {
        help = message.substr(pos + 7);
        message = message.substr(0, pos);
    }
    out << message;

    if (!diagnostic.span.isValid()) {
        out << "\n --> " << effectivePath;
        return out.str();
    }

    out << "\n --> " << effectivePath << ":" << diagnostic.span.line << ":" << diagnostic.span.column;

    const std::string lineText = lineAt(source, diagnostic.span.line);
    if (!lineText.empty()) {
        const std::string lineNumber = std::to_string(diagnostic.span.line);
        out << "\n " << lineNumber << " | " << lineText;
        out << "\n " << std::string(lineNumber.size(), ' ') << " | " << caretLine(diagnostic.span);
    }
    if (!help.empty()) out << "\n = help: " << help;

    return out.str();
}

std::string formatBuildDiagnostic(
    const Diagnostic& diagnostic,
    std::string_view path,
    std::string_view source) {
    std::ostringstream out;
    const std::string effectivePath = diagnostic.path.empty() ? std::string(path) : diagnostic.path;
    std::string message = diagnostic.message; std::string help;
    if (const size_t pos = message.find(" Hint: "); pos != std::string::npos) { help = message.substr(pos + 7); message = message.substr(0, pos); }
    out << severityName(diagnostic.severity) << "[" << diagnosticCode(diagnostic) << "]: " << message;

    auto render = [&](const SourceSpan& span, std::string_view label,
                      std::string_view labelPath, bool primary) {
        const std::string shownPath = labelPath.empty() ? effectivePath : std::string(labelPath);
        if (!span.isValid()) {
            return;
        }
        if (!primary && !labelPath.empty() && labelPath != effectivePath) {
            out << "\n = note: " << shownPath << ":" << span.line << ":" << span.column;
            if (!label.empty()) out << " " << label;
            return;
        }
        const std::string lineText = lineAt(source, span.line);
        out << "\n --> " << shownPath << ":" << span.line << ":" << span.column;
        if (!lineText.empty()) {
            const std::string lineNumber = std::to_string(span.line);
            out << "\n " << lineNumber << " | " << lineText;
            const std::string caret = clippedCaretLine(span, lineText);
            if (!caret.empty()) {
                out << "\n " << std::string(lineNumber.size(), ' ') << " | " << caret;
                if (!label.empty()) out << " " << label;
            }
        }
    };

    render(diagnostic.span, diagnostic.primaryLabel, {}, true);
    for (const auto& secondary : diagnostic.secondaryLabels) {
        render(secondary.span, secondary.label, secondary.path, false);
    }
    if (!diagnostic.span.isValid()) out << "\n --> " << effectivePath;
    if (!help.empty()) out << "\n = help: " << help;
    return out.str();
}

std::string formatDiagnostics(
    const std::vector<Diagnostic>& diagnostics,
    std::string_view path,
    std::string_view source) {
    std::ostringstream out;
    for (size_t i = 0; i < diagnostics.size(); ++i) {
        if (i > 0) {
            out << "\n\n";
        }
        out << formatDiagnostic(diagnostics[i], path, source);
    }
    return out.str();
}

} // namespace claw::frontend
