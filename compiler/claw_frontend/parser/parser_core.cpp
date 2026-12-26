#include "claw_frontend/parser/parser_internal.h"

#include "claw_frontend/lexer/literal_escapes.h"

#include <utility>

namespace claw::frontend {

using namespace parser_detail;

Parser::Parser(std::vector<Token> tokens) : tokens(std::move(tokens)) {}

namespace parser_detail {

void collectPickPatternBindings(const PickPattern* pattern, std::vector<std::string>& bindings) {
    if (!pattern) {
        return;
    }
    if (pattern->kind == PickPatternKind::Binding) {
        // A capitalized bare name is a payload-free variant tag
        // (Ok/Fail/Some/None), not a binding; semantic analysis
        // rebuilds the binding list after resolving bare names
        // against the picked type.
        if (pattern->name.empty() || pattern->name.front() < 'A' || pattern->name.front() > 'Z') {
            bindings.push_back(pattern->name);
        }
        return;
    }
    for (const auto& element : pattern->elements) {
        collectPickPatternBindings(element.get(), bindings);
    }
}

} // namespace parser_detail

const Token& Parser::peek() const {
    return tokens[pos];
}

const Token& Parser::previous() const {
    return pos > 0 ? tokens[pos - 1] : tokens[0];
}

Token Parser::advance() {
    if (!isAtEnd()) {
        ++pos;
    }
    return previous();
}

bool Parser::check(TokenKind kind) const {
    if (isAtEnd()) {
        return kind == TokenKind::Eof;
    }
    return peek().kind == kind;
}

bool Parser::checkAhead(size_t offset, TokenKind kind) const {
    return pos + offset < tokens.size() && tokens[pos + offset].kind == kind;
}

bool Parser::match(TokenKind kind) {
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

const Token& Parser::consumeToken(TokenKind kind, const std::string& message) {
    if (!check(kind)) {
        failAtCurrent(message);
    }

    const Token& token = peek();
    advance();
    return token;
}

const Token& Parser::consumeNameToken(const std::string& message) {
    if (!isNameToken(peek().kind)) {
        failAtCurrent(message);
    }
    const Token& token = peek();
    advance();
    return token;
}

void Parser::consume(TokenKind kind, const std::string& message) {
    consumeToken(kind, message);
}

bool Parser::isAtEnd() const {
    return peek().kind == TokenKind::Eof;
}

bool Parser::isNameToken(TokenKind kind) const {
    switch (kind) {
    case TokenKind::Identifier:
    case TokenKind::KwView:

    case TokenKind::KwRef:
    case TokenKind::KwMut:

    case TokenKind::KwAs:
    case TokenKind::KwOver:
    case TokenKind::KwSuper:
    case TokenKind::KwTrue:
    case TokenKind::KwFalse:
    case TokenKind::KwSelf:
        return true;
    default:
        return false;
    }
}

bool Parser::matchNameOrKeyword() {
    if (isNameToken(peek().kind)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::isTopLevelRecoveryPoint(TokenKind kind) const {
    return kind == TokenKind::KwImport || kind == TokenKind::KwFn || kind == TokenKind::KwShape ||
           kind == TokenKind::KwChoice || kind == TokenKind::KwShare || kind == TokenKind::Eof;
}

bool Parser::isStatementRecoveryPoint(TokenKind kind) const {
    return kind == TokenKind::KwVal || kind == TokenKind::KwVar ||
           kind == TokenKind::KwReturn || kind == TokenKind::KwIf ||
           kind == TokenKind::KwLoop || kind == TokenKind::KwScan || kind == TokenKind::KwScope ||
           kind == TokenKind::KwPick ||
           kind == TokenKind::KwStop || kind == TokenKind::KwSkip ||
           kind == TokenKind::KwRaw || kind == TokenKind::KwScope ||
           kind == TokenKind::RBrace || isTopLevelRecoveryPoint(kind);
}

void Parser::recordDiagnostic(const DiagnosticError& error) {
    diagnostics.insert(diagnostics.end(), error.diagnostics().begin(), error.diagnostics().end());
    // Bound recovery work on pathological input: thousands of
    // recovered errors make parsing (and diagnostic formatting)
    // quadratic. Past the cap the parse is fatal.
    if (diagnostics.size() > 100) {
        fatalError = true;
    }
}

void Parser::synchronizeTopLevel() {
    while (!isAtEnd()) {
        if (isTopLevelRecoveryPoint(peek().kind)) {
            return;
        }
        advance();
    }
}

void Parser::synchronizeStatement() {
    while (!isAtEnd()) {
        if (isStatementRecoveryPoint(peek().kind)) {
            return;
        }
        advance();
    }
}

SourceSpan Parser::spanFromToken(const Token& token) const {
    return SourceSpan{token.line, token.column, token.length == 0 ? 1 : token.length};
}

[[noreturn]] void Parser::failAtCurrent(const std::string& message) {
    // Tutor the three spellings a newcomer writes from habit
    // instead of reporting a bare unexpected token
    // (integration batch 28): Cat has no semicolons, no `=>` branches,
    // and a missing closing brace is named as unclosed with a
    // snippet on the last real token instead of a span past
    // the end of the file with no source line.
    std::string enriched = message;
    const auto appendHint = [&enriched](const std::string& hint) {
        if (enriched.find("Hint:") != std::string::npos) return;
        if (!enriched.empty() && enriched.back() != '.') enriched += '.';
        enriched += " Hint: " + hint;
    };
    const Token& current = peek();
    if (current.kind == TokenKind::Error &&
        current.text == "\xEF\xBB\xBF" && current.line == 1 &&
        current.column == 1) {
        failAt(current,
               "Unexpected byte-order mark (BOM) at the start of "
               "the file. Hint: save the file as UTF-8 without a "
               "BOM; Cat source starts with code or a comment.");
    }
    if (current.kind == TokenKind::Error && !current.text.empty() &&
        static_cast<unsigned char>(current.text[0]) >= 0x80) {
        // An invalid UTF-8 byte (in a comment, where the lexer
        // now reports it, or stray in code) is not a non-ASCII
        // identifier: name the encoding, coded and tutored
        // like the BOM and string-literal diagnostics.
        bool validUtf8 = true;
        for (size_t i = 0; i < current.text.size();) {
            const auto decoded =
                literal_escapes::decodeUtf8Scalar(current.text, i);
            if (!decoded.valid) {
                validUtf8 = false;
                break;
            }
            i += decoded.length;
        }
        if (!validUtf8) {
            failAt(current,
                   "Invalid UTF-8 in source file. Hint: save the "
                   "file as UTF-8 (without a BOM); Cat source is "
                   "UTF-8 text, including comments and strings.");
        }
        appendHint("identifiers and keywords are ASCII letters, "
                   "digits, and `_`; non-ASCII text belongs in "
                   "strings and comments, so rename this "
                   "identifier with ASCII letters.");
        failAt(current, enriched);
    }
    if (current.text == ";") {
        appendHint("Cat has no semicolons; a statement ends "
                   "where the next one begins, so remove the `;`.");
        failAt(current, enriched);
    }
    if (current.kind == TokenKind::Equal &&
        checkAhead(1, TokenKind::Greater) &&
        tokens[pos + 1].line == current.line &&
        tokens[pos + 1].column == current.column + 1) {
        appendHint("`=>` is not Cat syntax; a `pick` branch is "
                   "a pattern followed directly by its block, "
                   "for example `ready { println(0) }`.");
        SourceSpan span = spanFromToken(current);
        span.length = 2;
        failAtSpan(span, enriched);
    }
    if (current.kind == TokenKind::Eof &&
        message.rfind("Expected '}'", 0) == 0) {
        appendHint("the block opened earlier is never closed; "
                   "add the missing `}` at the end of the block.");
        failAt(previous(), enriched);
    }
    failAt(current, enriched);
}

[[noreturn]] void Parser::failAt(const Token& token, const std::string& message) {
    failAtSpan(spanFromToken(token), message);
}

[[noreturn]] void Parser::failAtSpan(SourceSpan span, const std::string& message) {
    throw DiagnosticError(
        "Parsing failed.",
        std::vector<Diagnostic>{Diagnostic{"parse", message, span}});
}

} // namespace claw::frontend
