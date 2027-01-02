#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/lexer/literal_escapes.h"

#include <cctype>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace claw::frontend {

Lexer::Lexer(std::string_view source) : source(source) {}

char Lexer::peek() const {
    return peekAhead(0);
}

char Lexer::peekAhead(size_t offset) const {
    const size_t index = pos + offset;
    if (index >= source.length()) return '\0';
    return source[index];
}

char Lexer::advance() {
    char c = source[pos++];
    if (c == '\n') {
        ++line;
        column = 1;
    } else {
        ++column;
    }
    return c;
}

bool Lexer::isAtEnd() const {
    return pos >= source.length();
}

void Lexer::consumeCommentChar() {
    if (isAtEnd()) {
        return;
    }
    if (static_cast<unsigned char>(peek()) < 0x80) {
        advance();
        return;
    }
    const literal_escapes::DecodedScalar decoded =
        literal_escapes::decodeUtf8Scalar(source, pos);
    if (!decoded.valid && !invalidUtf8InComment) {
        invalidUtf8InComment = true;
        invalidUtf8Line = line;
        invalidUtf8Column = column;
        invalidUtf8Text = std::string(source.substr(pos, 1));
    }
    const size_t length = decoded.valid ? decoded.length : 1;
    for (size_t i = 0; i < length && !isAtEnd(); ++i) {
        advance();
    }
}

bool Lexer::skipBlockComment() {
    if (peek() != '/' || peekAhead(1) != '*') {
        return false;
    }

    const size_t startLine = line;
    const size_t startColumn = column;
    advance();
    advance();
    size_t depth = 1;
    while (!isAtEnd() && depth > 0) {
        if (peek() == '/' && peekAhead(1) == '*') {
            advance();
            advance();
            ++depth;
            continue;
        }
        if (peek() == '*' && peekAhead(1) == '/') {
            advance();
            advance();
            --depth;
            continue;
        }
        consumeCommentChar();
    }
    if (depth > 0) {
        unterminatedBlockComment = true;
        unterminatedBlockCommentLine = startLine;
        unterminatedBlockCommentColumn = startColumn;
    }
    return true;
}

void Lexer::skipWhitespace() {
    while (!isAtEnd()) {
        const unsigned char c = static_cast<unsigned char>(peek());
        if (std::isspace(c)) {
            advance();
            continue;
        }
        if (peek() == '/' && peekAhead(1) == '/' &&
            !(documentationCommentAllowed() && peekAhead(2) == '/')) {
            while (!isAtEnd() && peek() != '\n') {
                consumeCommentChar();
            }
            continue;
        }
        if (skipBlockComment()) {
            continue;
        }
        break;
    }
}

bool Lexer::documentationCommentAllowed() const {
    return braceDepth == 0 ||
           (braceDepth == 1 && !braceIsImplementsBlock.empty() &&
            braceIsImplementsBlock.back());
}

Token Lexer::readDocComment() {
    const size_t startLine = line;
    const size_t startColumn = column;
    const size_t startPos = pos;
    advance();
    advance();
    advance();

    std::string text;
    while (!isAtEnd() && peek() != '\n' && peek() != '\r') {
        const size_t charPos = pos;
        consumeCommentChar();
        text += source.substr(charPos, pos - charPos);
    }
    return makeToken(TokenKind::DocComment, std::move(text), startLine, startColumn, pos - startPos);
}

Token Lexer::makeToken(
    TokenKind kind,
    std::string text,
    size_t startLine,
    size_t startColumn,
    size_t tokenLength) const {
    return Token{kind, std::move(text), startLine, startColumn, tokenLength};
}

Token Lexer::readIdentifierOrKeyword() {
    const size_t startLine = line;
    const size_t startColumn = column;
    const size_t startPos = pos;

    std::string text;
    while (!isAtEnd() && (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')) {
        text += advance();
    }

    static const std::unordered_map<std::string, TokenKind> keywords = {
        {"fn", TokenKind::KwFn}, {"val", TokenKind::KwVal}, {"var", TokenKind::KwVar},
        {"return", TokenKind::KwReturn},
        {"if", TokenKind::KwIf}, {"else", TokenKind::KwElse},
        {"loop", TokenKind::KwLoop}, {"scan", TokenKind::KwScan}, {"stop", TokenKind::KwStop},
        {"skip", TokenKind::KwSkip}, {"shape", TokenKind::KwShape}, {"choice", TokenKind::KwChoice},
        {"view", TokenKind::KwView}, {"scope", TokenKind::KwScope},
        {"import", TokenKind::KwImport}, {"share", TokenKind::KwShare}, {"super", TokenKind::KwSuper},
        {"pick", TokenKind::KwPick}, {"raw", TokenKind::KwRaw},
        {"as", TokenKind::KwAs}, {"over", TokenKind::KwOver},
        {"and", TokenKind::KwAnd}, {"or", TokenKind::KwOr}, {"not", TokenKind::KwNot},
        {"in", TokenKind::KwIn},
        {"ref", TokenKind::KwRef}, {"mut", TokenKind::KwMut}, {"try", TokenKind::KwTry},
        {"foreign", TokenKind::KwForeign}, {"static", TokenKind::KwStatic},
        {"contract", TokenKind::KwContract}, {"implements", TokenKind::KwImplements},
        {"with", TokenKind::KwWith}, {"self", TokenKind::KwSelf},
        {"true", TokenKind::KwTrue}, {"false", TokenKind::KwFalse},
        {"is", TokenKind::KwIs}
    };

    const auto it = keywords.find(text);
    return makeToken(
        it != keywords.end() ? it->second : TokenKind::Identifier,
        text,
        startLine,
        startColumn,
        pos - startPos);
}

Token Lexer::readNumber(bool allowFraction) {
    const size_t startLine = line;
    const size_t startColumn = column;
    const size_t startPos = pos;

    std::string text;

    if (peek() == '0' && (peekAhead(1) == 'x' || peekAhead(1) == 'b' || peekAhead(1) == 'o')) {
        text += advance();
        text += advance();
        while (!isAtEnd() && (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')) {
            text += advance();
        }
        return makeToken(TokenKind::IntLiteral, text, startLine, startColumn, pos - startPos);
    }

    const auto readDecimalDigitsAndSeparators = [&]() {
        while (!isAtEnd()) {
            const unsigned char current = static_cast<unsigned char>(peek());
            if (std::isdigit(current)) {
                text += advance();
                continue;
            }
            if (peek() == '_' && !std::isalpha(static_cast<unsigned char>(peekAhead(1)))) {
                text += advance();
                continue;
            }
            break;
        }
    };
    readDecimalDigitsAndSeparators();

    bool isFloat = false;
    if (allowFraction && !isAtEnd() && peek() == '.' && std::isdigit(static_cast<unsigned char>(peekAhead(1)))) {
        isFloat = true;
        text += advance();
        readDecimalDigitsAndSeparators();
    }

    const auto hasExponent = [&]() {
        if (isAtEnd() || (peek() != 'e' && peek() != 'E')) {
            return false;
        }

        size_t nextPos = pos + 1;
        if (nextPos < source.length() && (source[nextPos] == '+' || source[nextPos] == '-')) {
            ++nextPos;
        }

        return nextPos < source.length() && std::isdigit(static_cast<unsigned char>(source[nextPos]));
    };

    if (hasExponent()) {
        isFloat = true;
        text += advance();
        if (!isAtEnd() && (peek() == '+' || peek() == '-')) {
            text += advance();
        }
        readDecimalDigitsAndSeparators();
    }

    if (!isAtEnd() && peek() == '_' && std::isalpha(static_cast<unsigned char>(peekAhead(1)))) {
        text += advance();
        while (!isAtEnd() && (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')) {
            text += advance();
        }
    }

    return makeToken(isFloat ? TokenKind::FloatLiteral : TokenKind::IntLiteral, text, startLine, startColumn, pos - startPos);
}

Token Lexer::readString() {
    const size_t startLine = line;
    const size_t startColumn = column;
    const size_t startPos = pos;

    advance();
    const size_t contentStart = pos;
    size_t contentEnd = pos;
    bool terminated = false;
    bool rawLineBreak = false;
    while (!isAtEnd()) {
        if (peek() == '"') {
            contentEnd = pos;
            advance();
            terminated = true;
            break;
        }
        if (peek() == '\n' || peek() == '\r') {
            contentEnd = pos;
            rawLineBreak = true;
            break;
        }
        if (peek() == '\\') {
            advance();
            if (isAtEnd()) {
                contentEnd = pos;
                break;
            }
            if (peek() == '\n' || peek() == '\r') {
                contentEnd = pos;
                rawLineBreak = true;
                break;
            }
            advance();
            continue;
        }
        advance();
    }
    if (!terminated && !rawLineBreak) {
        contentEnd = pos;
    }

    const std::string_view content = source.substr(contentStart, contentEnd - contentStart);
    const auto decoded = literal_escapes::decodeStringContent(content);
    std::string errorMessage;
    if (!decoded.valid()) {
        errorMessage = literal_escapes::errorMessage(decoded.error, literal_escapes::LiteralKind::String);
    } else if (rawLineBreak) {
        errorMessage = "Unterminated string literal; raw line breaks are not allowed.";
    } else if (!terminated) {
        errorMessage = "Unterminated string literal.";
    }

    const TokenKind kind = errorMessage.empty() ? TokenKind::StringLiteral : TokenKind::StringError;
    std::string tokenText = errorMessage.empty() ? std::string(content) : std::move(errorMessage);
    return makeToken(
        kind,
        std::move(tokenText),
        startLine,
        startColumn,
        pos - startPos);
}


Token Lexer::readFStringSegment(bool first) {
    const size_t startLine = line;
    const size_t startColumn = column;
    const size_t startPos = pos;
    std::string text;
    const auto error = [&](const std::string& message) {
        return makeToken(TokenKind::FStringError, message, startLine, startColumn, pos - startPos);
    };
    while (!isAtEnd()) {
        const char c = peek();
        if (c == '"') {
            advance();
            const auto decoded = literal_escapes::decodeStringContent(text);
            if (!decoded.valid()) {
                return error(literal_escapes::errorMessage(
                    decoded.error, literal_escapes::LiteralKind::String));
            }
            return makeToken(TokenKind::FStringEnd, text, startLine, startColumn, pos - startPos);
        }
        if (c == '\n' || c == '\r') {
            return error("Unterminated f-string literal; raw line breaks are not allowed.");
        }
        if (c == '{') {
            if (peekAhead(1) == '{') {
                advance();
                advance();
                text += '{';
                continue;
            }
            advance();
            const auto decoded = literal_escapes::decodeStringContent(text);
            if (!decoded.valid()) {
                return error(literal_escapes::errorMessage(
                    decoded.error, literal_escapes::LiteralKind::String));
            }
            return makeToken(
                first ? TokenKind::FStringStart : TokenKind::FStringMiddle,
                text, startLine, startColumn, pos - startPos);
        }
        if (c == '}') {
            if (peekAhead(1) == '}') {
                advance();
                advance();
                text += '}';
                continue;
            }
            return error(
                "Unmatched `}` in f-string: write `}}` for a literal closing "
                "brace, or close the interpolation with a single `}` after "
                "an expression.");
        }
        if (c == '\\') {
            text += advance();
            if (isAtEnd() || peek() == '\n' || peek() == '\r') {
                return error("Unterminated f-string literal.");
            }
            text += advance();
            continue;
        }
        text += advance();
    }
    return error("Unterminated f-string literal.");
}

Token Lexer::readChar() {
    const size_t startLine = line;
    const size_t startColumn = column;
    const size_t startPos = pos;

    advance();
    uint32_t scalarValue = 0;
    size_t scalarCount = 0;
    std::string errorMessage;
    const auto setError = [&](const std::string& message) {
        if (errorMessage.empty()) {
            errorMessage = message;
        }
    };

    while (!isAtEnd() && peek() != '\'' && peek() != '\n') {
        if (peek() == '\\') {
            const auto escaped = literal_escapes::decodeEscape(source, pos, true);
            const size_t consumeLength = escaped.length == 0 ? 1 : escaped.length;
            for (size_t i = 0; i < consumeLength && !isAtEnd(); ++i) {
                advance();
            }
            if (!escaped.valid()) {
                setError(literal_escapes::errorMessage(escaped.error, literal_escapes::LiteralKind::Character));
            } else {
                if (scalarCount == 0) {
                    scalarValue = escaped.value;
                }
                ++scalarCount;
            }
            continue;
        }

        const literal_escapes::DecodedScalar decoded = literal_escapes::decodeUtf8Scalar(source, pos);
        if (!decoded.valid) {
            setError("Invalid UTF-8 in character literal.");
            const size_t consumeLength = decoded.length == 0 ? 1 : decoded.length;
            for (size_t i = 0; i < consumeLength && !isAtEnd() && peek() != '\'' && peek() != '\n'; ++i) {
                advance();
            }
            continue;
        }
        if (scalarCount == 0) {
            scalarValue = decoded.value;
        }
        ++scalarCount;
        for (size_t i = 0; i < decoded.length; ++i) {
            advance();
        }
    }

    const bool terminated = !isAtEnd() && peek() == '\'';
    if (terminated) {
        advance();
    }
    if (!terminated && errorMessage.empty()) {
        errorMessage = "Unterminated character literal.";
    } else if (errorMessage.empty() && scalarCount != 1) {
        errorMessage = "Character literal must contain exactly one Unicode scalar value.";
    }

    return makeToken(
        errorMessage.empty() ? TokenKind::CharLiteral : TokenKind::CharError,
        errorMessage.empty() ? std::to_string(scalarValue) : errorMessage,
        startLine,
        startColumn,
        pos - startPos);
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;
    // F-string interpolation frames: brace depth inside each open
    // `{ ... }`. A `}` at depth 0 resumes f-string text mode.
    std::vector<size_t> interpolationDepths;
    bool resumeFString = false;

    while (!isAtEnd()) {
        if (resumeFString) {
            resumeFString = false;
            tokens.push_back(readFStringSegment(false));
            if (tokens.back().kind == TokenKind::FStringMiddle) {
                interpolationDepths.push_back(0);
            }
            continue;
        }
        skipWhitespace();
        if (invalidUtf8InComment) {
            // Cat source is UTF-8, comments included: surface
            // the first invalid byte as an Error token at its
            // exact position; the parser tutors re-saving as
            // UTF-8, coded like the BOM/string diagnostics.
            tokens.push_back(makeToken(TokenKind::Error,
                                       invalidUtf8Text,
                                       invalidUtf8Line,
                                       invalidUtf8Column, 1));
            break;
        }
        if (isAtEnd()) {
            if (unterminatedBlockComment) {
                tokens.push_back(makeToken(
                    TokenKind::CommentError,
                    "Unterminated block comment.",
                    unterminatedBlockCommentLine,
                    unterminatedBlockCommentColumn,
                    2));
            }
            break;
        }

        if (documentationCommentAllowed() && peek() == '/' && peekAhead(1) == '/' && peekAhead(2) == '/') {
            tokens.push_back(readDocComment());
            if (invalidUtf8InComment) {
                tokens.back() = makeToken(TokenKind::Error,
                                          invalidUtf8Text,
                                          invalidUtf8Line,
                                          invalidUtf8Column, 1);
                break;
            }
            continue;
        }

        const size_t startLine = line;
        const size_t startColumn = column;
        const size_t startPos = pos;
        const char c = peek();

        if (c == 'f' && peekAhead(1) == '"') {
            advance();
            advance();
            tokens.push_back(readFStringSegment(true));
            if (tokens.back().kind == TokenKind::FStringStart) {
                interpolationDepths.push_back(0);
            }
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            tokens.push_back(readIdentifierOrKeyword());
            // Keywords return through this branch, ahead of the
            // brace tracking at the loop foot, so the
            // `implements`-block arming happens here: a
            // top-level `implements` arms the next `{` as the
            // method block; another declaration keyword disarms
            // it, so a malformed header cannot claim the next
            // declaration's brace during recovery.
            if (braceDepth == 0) {
                switch (tokens.back().kind) {
                    case TokenKind::KwImplements:
                        pendingImplementsBlock = true;
                        break;
                    case TokenKind::KwFn:
                    case TokenKind::KwShape:
                    case TokenKind::KwChoice:
                    case TokenKind::KwContract:
                    case TokenKind::KwStatic:
                    case TokenKind::KwImport:
                    case TokenKind::KwForeign:
                        pendingImplementsBlock = false;
                        break;
                    default:
                        break;
                }
            }
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            const bool allowFraction = tokens.empty() || tokens.back().kind != TokenKind::Dot;
            tokens.push_back(readNumber(allowFraction));
            continue;
        }
        if (c == '"') {
            tokens.push_back(readString());
            continue;
        }
        if (c == '\'') {
            tokens.push_back(readChar());
            continue;
        }

        if (!interpolationDepths.empty() && c == '}') {
            if (interpolationDepths.back() == 0) {
                advance();
                interpolationDepths.pop_back();
                resumeFString = true;
                continue;
            }
            --interpolationDepths.back();
        } else if (!interpolationDepths.empty() && c == '{') {
            ++interpolationDepths.back();
        }

        advance();
        switch (c) {
            case '[':
                tokens.push_back(makeToken(TokenKind::LBracket, "[", startLine, startColumn, 1));
                break;
            case ']':
                tokens.push_back(makeToken(TokenKind::RBracket, "]", startLine, startColumn, 1));
                break;
            case '{':
                tokens.push_back(makeToken(TokenKind::LBrace, "{", startLine, startColumn, 1));
                break;
            case '}':
                tokens.push_back(makeToken(TokenKind::RBrace, "}", startLine, startColumn, 1));
                break;
            case '(':
                tokens.push_back(makeToken(TokenKind::LParen, "(", startLine, startColumn, 1));
                break;
            case ')':
                tokens.push_back(makeToken(TokenKind::RParen, ")", startLine, startColumn, 1));
                break;
            case ':':
                tokens.push_back(makeToken(TokenKind::Colon, ":", startLine, startColumn, 1));
                break;
            case '=':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::EqEq, "==", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Equal, "=", startLine, startColumn, 1));
                }
                break;
            case '-':
                if (!isAtEnd() && peek() == '>') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::Arrow, "->", startLine, startColumn, pos - startPos));
                } else if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::MinusEqual, "-=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Minus, "-", startLine, startColumn, 1));
                }
                break;
            case ',':
                tokens.push_back(makeToken(TokenKind::Comma, ",", startLine, startColumn, 1));
                break;
            case '.':
                if (!isAtEnd() && peek() == '.') {
                    advance();
                    if (!isAtEnd() && peek() == '=') {
                        advance();
                        tokens.push_back(makeToken(TokenKind::DotDotEqual, "..=", startLine, startColumn, pos - startPos));
                    } else {
                        tokens.push_back(makeToken(TokenKind::DotDot, "..", startLine, startColumn, pos - startPos));
                    }
                } else {
                    tokens.push_back(makeToken(TokenKind::Dot, ".", startLine, startColumn, 1));
                }
                break;
            case '!':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::NotEq, "!=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Bang, "!", startLine, startColumn, 1));
                }
                break;
            case '<':
                if (!isAtEnd() && peek() == '<') {
                    advance();
                    if (!isAtEnd() && peek() == '=') {
                        advance();
                        tokens.push_back(makeToken(TokenKind::ShiftLeftEqual, "<<=", startLine, startColumn, pos - startPos));
                    } else {
                        tokens.push_back(makeToken(TokenKind::ShiftLeft, "<<", startLine, startColumn, pos - startPos));
                    }
                } else if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::LessEq, "<=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Less, "<", startLine, startColumn, 1));
                }
                break;
            case '>':
                if (!isAtEnd() && peek() == '>') {
                    advance();
                    if (!isAtEnd() && peek() == '=') {
                        advance();
                        tokens.push_back(makeToken(TokenKind::ShiftRightEqual, ">>=", startLine, startColumn, pos - startPos));
                    } else {
                        tokens.push_back(makeToken(TokenKind::ShiftRight, ">>", startLine, startColumn, pos - startPos));
                    }
                } else if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::GreaterEq, ">=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Greater, ">", startLine, startColumn, 1));
                }
                break;
            case '@':
                tokens.push_back(makeToken(TokenKind::At, "@", startLine, startColumn, 1));
                break;
            case '&':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::AmpEqual, "&=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Amp, "&", startLine, startColumn, 1));
                }
                break;
            case '|':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::PipeEqual, "|=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Pipe, "|", startLine, startColumn, 1));
                }
                break;
            case '^':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::CaretEqual, "^=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Caret, "^", startLine, startColumn, 1));
                }
                break;
            case '~':
                tokens.push_back(makeToken(TokenKind::Tilde, "~", startLine, startColumn, 1));
                break;
            case '+':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::PlusEqual, "+=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Plus, "+", startLine, startColumn, 1));
                }
                break;
            case '*':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::StarEqual, "*=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Star, "*", startLine, startColumn, 1));
                }
                break;
            case '/':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::SlashEqual, "/=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Slash, "/", startLine, startColumn, 1));
                }
                break;
            case '%':
                if (!isAtEnd() && peek() == '=') {
                    advance();
                    tokens.push_back(makeToken(TokenKind::PercentEqual, "%=", startLine, startColumn, pos - startPos));
                } else {
                    tokens.push_back(makeToken(TokenKind::Percent, "%", startLine, startColumn, 1));
                }
                break;
            default: {
                // A non-ASCII character is one Error token over
                // its whole UTF-8 sequence, not one per byte, so
                // the parser can name it (BOM, non-ASCII
                // identifier) with one span. Invalid bytes stay
                // single-byte errors.
                const unsigned char lead = static_cast<unsigned char>(c);
                size_t length = 1;
                if (lead >= 0xC2 && lead <= 0xDF) length = 2;
                else if (lead >= 0xE0 && lead <= 0xEF) length = 3;
                else if (lead >= 0xF0 && lead <= 0xF4) length = 4;
                std::string text(1, c);
                while (text.size() < length && !isAtEnd() &&
                       (static_cast<unsigned char>(peek()) & 0xC0) == 0x80) {
                    text += advance();
                }
                tokens.push_back(makeToken(TokenKind::Error, text,
                                           startLine, startColumn,
                                           text.size()));
                break;
            }
        }

        if (!tokens.empty() && tokens.back().kind == TokenKind::LBrace) {
            braceIsImplementsBlock.push_back(pendingImplementsBlock);
            pendingImplementsBlock = false;
            ++braceDepth;
        } else if (!tokens.empty() && tokens.back().kind == TokenKind::RBrace && braceDepth > 0) {
            --braceDepth;
            if (!braceIsImplementsBlock.empty()) {
                braceIsImplementsBlock.pop_back();
            }
        }
    }

    tokens.push_back(makeToken(TokenKind::Eof, "", line, column, 1));
    return tokens;
}

} // namespace claw::frontend
