#include "claw_frontend/parser/parser_internal.h"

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

const Token& Parser::peekAhead(size_t offset) const {
    const size_t index = pos + offset < tokens.size()
        ? pos + offset
        : tokens.size() - 1;
    return tokens[index];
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
    failAt(peek(), message);
}

[[noreturn]] void Parser::failAt(const Token& token, const std::string& message) {
    throw DiagnosticError(
        "Parsing failed.",
        std::vector<Diagnostic>{Diagnostic{"parse", message, spanFromToken(token)}});
}

} // namespace claw::frontend
