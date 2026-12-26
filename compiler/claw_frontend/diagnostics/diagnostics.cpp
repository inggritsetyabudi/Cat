#include "claw_frontend/diagnostics/diagnostics.h"

#include <algorithm>
#include <sstream>

namespace claw::frontend {

namespace {

std::string diagnosticCode(const Diagnostic& d) {
    // An explicit code from the reporting site wins: semantic
    // diagnostics carry their CAT01xx category this way, chosen at
    // the site that knows the rule, never guessed from the message
    // text. The stage mapping below covers the families whose code
    // is the stage (lexer/parse/module/entry/doc/dead-code).
    if (!d.code.empty()) return d.code;
    if (d.stage == "lexer") return "CAT0001";
    if (d.stage == "parse") return "CAT0002";
    if (d.stage == "module") return "CAT0003";
    if (d.stage == "entry") return "CAT0004";
    // Workspace entry resolution (missing root main.cat, a
    // folder without claw.toml) is the same entry family;
    // claw.toml config errors are their own family so a bad
    // manifest never reports as the generic CAT0000 bucket.
    if (d.stage == "workspace") return "CAT0004";
    if (d.stage == "config") return "CAT0005";
    if (d.stage == "ownership") {
        // A closure escape is a borrow conflict (CAT0202, the
        // code the MIR gate gives the same escape at build),
        // even though its tutor hint names the `move`
        // spelling that would make it legal -- and a `move`
        // capture of a view, whose wording says so honestly,
        // keeps the same code.
        if (d.message.find("closure escapes its owner") != std::string::npos) return "CAT0202";
        if (d.message.find("mov") != std::string::npos || d.message.find("Move") != std::string::npos) return "CAT0201";
        if (d.message.find("borrow") != std::string::npos) return "CAT0202";
        return "CAT0200";
    }
    // Defensive only: every semantic reporting site passes an
    // explicit CAT01xx code, so a codeless semantic diagnostic is
    // a compiler-side omission, reported as the residual category
    // instead of resurrecting the retired generic bucket.
    if (d.stage == "semantic") return "CAT0119";
    if (d.stage == "doc") return "CAT0007";
    if (d.stage == "dead-code") return "CAT0301";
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


// A diagnostic message can embed a giant identifier or literal from
// damaged source; bound what is printed so one diagnostic stays
// readable. Tutor text is far shorter than this in practice.
std::string sanitizeUtf8ForEcho(std::string_view line);

std::string boundedMessage(std::string_view message) {
    constexpr size_t kMaxMessage = 1000;
    if (message.size() <= kMaxMessage) {
        // A message can embed a raw identifier/literal from
        // damaged source; it gets the same terminal-safe
        // echo as the source snippet.
        return sanitizeUtf8ForEcho(message);
    }
    size_t cut = kMaxMessage;
    while (cut > 0 &&
           (static_cast<unsigned char>(message[cut]) & 0xC0) == 0x80) {
        --cut; // do not split a UTF-8 sequence
    }
    return sanitizeUtf8ForEcho(message.substr(0, cut)) + "...";
}

struct Snippet {
    std::string text;
    std::string caret;
};

// The source line echoed under a diagnostic, windowed around the
// span when the line is long: echoing a whole generated/minified
// line per diagnostic makes output quadratic in the line length.
// The echoed text must itself be safe to print: a source or
// config file carrying terminal escapes (ESC/OSC sequences in a
// comment, say) or invalid UTF-8 bytes -- often the very error
// being reported -- must not inject raw control bytes into
// stderr. Each unsafe byte becomes '?' -- one byte, so
// byte-column caret alignment is unchanged; valid UTF-8
// sequences (strict: no overlong forms, no surrogates, nothing
// above U+10FFFF, no C1 controls) and tab pass through.
std::string sanitizeUtf8ForEcho(std::string_view line) {
    std::string out;
    out.reserve(line.size());
    size_t i = 0;
    while (i < line.size()) {
        const unsigned char lead = static_cast<unsigned char>(line[i]);
        if (lead < 0x80) {
            const bool printable =
                lead == '\t' || (lead >= 0x20 && lead != 0x7f);
            out += printable ? line[i] : '?';
            ++i;
            continue;
        }
        size_t length = 0;
        if (lead >= 0xC2 && lead <= 0xDF) length = 2;
        else if (lead >= 0xE0 && lead <= 0xEF) length = 3;
        else if (lead >= 0xF0 && lead <= 0xF4) length = 4;
        bool valid = length != 0 && i + length <= line.size();
        for (size_t k = 1; valid && k < length; ++k) {
            valid = (static_cast<unsigned char>(line[i + k]) & 0xC0) == 0x80;
        }
        if (valid && length >= 2) {
            const unsigned char second =
                static_cast<unsigned char>(line[i + 1]);
            // C1 controls (U+0080..U+009F) are terminal
            // controls too; overlong forms and surrogates are
            // not valid UTF-8 at all.
            valid = !(lead == 0xC2 && second < 0xA0) &&
                    !(lead == 0xE0 && second < 0xA0) &&
                    !(lead == 0xED && second > 0x9F) &&
                    !(lead == 0xF0 && second < 0x90) &&
                    !(lead == 0xF4 && second > 0x8F);
        }
        if (valid) {
            out.append(line.substr(i, length));
            i += length;
        } else {
            out += '?';
            ++i;
        }
    }
    return out;
}

Snippet makeSnippet(std::string_view rawLine, const SourceSpan& span,
                    bool legacyCaret = false) {
    const std::string sanitized = sanitizeUtf8ForEcho(rawLine);
    const std::string_view line = sanitized;
    constexpr size_t kWindow = 160;
    if (line.size() <= kWindow) {
        if (legacyCaret) {
            // The legacy formatter's caret contract is unclipped
            // (pinned by the diagnostic-format suite); a real span
            // on a short line is bounded by the line itself. Long
            // lines still window below, which is where a giant
            // token span would otherwise flood the output.
            const size_t padding = span.isValid() ? span.column - 1 : 0;
            return {std::string(line),
                    std::string(padding, ' ') +
                        std::string(std::max<size_t>(1, span.length), '^')};
        }
        return {std::string(line), clippedCaretLine(span, line)};
    }
    const size_t column = std::min(
        span.isValid() ? span.column - 1 : size_t{0}, line.size());
    size_t start = column > 60 ? column - 60 : 0;
    if (start + kWindow > line.size()) {
        start = line.size() - kWindow;
    }
    // Do not split a UTF-8 sequence at either window edge.
    const auto isContinuation = [](char c) {
        return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
    };
    while (start < line.size() && isContinuation(line[start])) {
        ++start;
    }
    size_t end = std::min(line.size(), start + kWindow);
    while (end > start && end < line.size() && isContinuation(line[end])) {
        --end;
    }
    Snippet snippet;
    if (start > 0) {
        snippet.text += "...";
    }
    const size_t caretOffset = snippet.text.size() +
        (column >= start && column < end ? column - start : 0);
    snippet.text += line.substr(start, end - start);
    if (end < line.size()) {
        snippet.text += "...";
    }
    for (size_t i = 0; i < caretOffset; ++i) {
        snippet.caret += snippet.text[i] == '\t' ? '\t' : ' ';
    }
    const size_t available = end > column ? end - column : 1;
    const size_t width = std::min(std::max<size_t>(1, span.length), available);
    snippet.caret += std::string(width, '^');
    return snippet;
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
    const std::string effectivePath = sanitizeUtf8ForEcho(diagnostic.path.empty() ? path : std::string_view(diagnostic.path));

    out << severityName(diagnostic.severity) << "[" << diagnosticCode(diagnostic) << "]: ";
    std::string message = boundedMessage(diagnostic.message);
    std::string help;
    if (const size_t pos = message.find(" Hint: "); pos != std::string::npos) {
        help = message.substr(pos + 7);
        message = message.substr(0, pos);
    }
    out << message;

    if (!diagnostic.span.isValid()) {
        out << "\n --> " << effectivePath;
        // A spanless diagnostic (workspace/entry/module shape)
        // still carries its tutor: dropping the help here made
        // every folder-rule rejection lose its Hint.
        if (!help.empty()) out << "\n = help: " << help;
        return out.str();
    }

    out << "\n --> " << effectivePath << ":" << diagnostic.span.line << ":" << diagnostic.span.column;

    const std::string lineText = lineAt(source, diagnostic.span.line);
    if (!lineText.empty()) {
        const std::string lineNumber = std::to_string(diagnostic.span.line);
        const Snippet snippet = makeSnippet(lineText, diagnostic.span, true);
        out << "\n " << lineNumber << " | " << snippet.text;
        out << "\n " << std::string(lineNumber.size(), ' ') << " | " << snippet.caret;
    }
    if (!help.empty()) out << "\n = help: " << help;

    return out.str();
}

std::string formatBuildDiagnostic(
    const Diagnostic& diagnostic,
    std::string_view path,
    std::string_view source) {
    std::ostringstream out;
    const std::string effectivePath = sanitizeUtf8ForEcho(diagnostic.path.empty() ? path : std::string_view(diagnostic.path));
    std::string message = boundedMessage(diagnostic.message); std::string help;
    if (const size_t pos = message.find(" Hint: "); pos != std::string::npos) { help = message.substr(pos + 7); message = message.substr(0, pos); }
    out << severityName(diagnostic.severity) << "[" << diagnosticCode(diagnostic) << "]: " << message;

    auto render = [&](const SourceSpan& span, std::string_view label,
                      std::string_view labelPath, bool primary) {
        const std::string shownPath = labelPath.empty() ? effectivePath : sanitizeUtf8ForEcho(labelPath);
        if (!span.isValid()) {
            return;
        }
        if (!primary && !labelPath.empty() && labelPath != effectivePath) {
            out << "\n = note: " << shownPath << ":" << span.line << ":" << span.column;
            if (!label.empty()) out << " " << sanitizeUtf8ForEcho(label);
            return;
        }
        const std::string lineText = lineAt(source, span.line);
        out << "\n --> " << shownPath << ":" << span.line << ":" << span.column;
        if (!lineText.empty()) {
            const std::string lineNumber = std::to_string(span.line);
            const Snippet snippet = makeSnippet(lineText, span);
            out << "\n " << lineNumber << " | " << snippet.text;
            if (!snippet.caret.empty()) {
                out << "\n " << std::string(lineNumber.size(), ' ') << " | " << snippet.caret;
                if (!label.empty()) out << " " << sanitizeUtf8ForEcho(label);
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

std::string suppressedDiagnosticsNote(size_t suppressed, bool anyError) {
    return std::string(anyError ? "error" : "warning") +
        "[CAT0000]: " + std::to_string(suppressed) +
        " further diagnostics suppressed (only the first " +
        std::to_string(kMaxPrintedDiagnostics) +
        " are shown). Hint: fix the diagnostics above and re-run; "
        "the rest usually follow from the same root cause.";
}

std::string formatDiagnostics(
    const std::vector<Diagnostic>& diagnostics,
    std::string_view path,
    std::string_view source) {
    std::ostringstream out;
    const size_t shown = std::min(diagnostics.size(), kMaxPrintedDiagnostics);
    for (size_t i = 0; i < shown; ++i) {
        if (i > 0) {
            out << "\n\n";
        }
        out << formatDiagnostic(diagnostics[i], path, source);
    }
    if (diagnostics.size() > shown) {
        bool anyError = false;
        for (size_t i = shown; i < diagnostics.size(); ++i) {
            anyError = anyError ||
                diagnostics[i].severity == DiagnosticSeverity::Error;
        }
        out << "\n\n" << suppressedDiagnosticsNote(
            diagnostics.size() - shown, anyError);
    }
    return out.str();
}

} // namespace claw::frontend
