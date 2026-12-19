#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace claw::frontend {

enum class TokenKind {
    // Keywords
    KwFn, KwVal, KwVar, KwReturn, KwIf, KwElse,
    KwLoop, KwScan, KwStop, KwSkip, KwShape, KwChoice, KwView, KwScope,
    KwImport, KwShare, KwSuper,
    KwAs, KwOver, KwFail, KwPick, KwRaw, KwAnd, KwOr, KwNot, KwIn,
    KwRef, KwMut, KwTry, KwForeign, KwStatic,
    KwContract, KwImplements, KwWith, KwSelf, KwTrue, KwFalse, KwIs,

    // Punctuation
    LBracket, RBracket,
    LBrace, RBrace,
    LParen, RParen,
    Colon,
    Equal, PlusEqual, MinusEqual, StarEqual, SlashEqual, PercentEqual,
    Arrow,
    Comma,
    Dot, DotDot, DotDotEqual,
    Bang,
    EqEq, NotEq,
    Less, LessEq,
    Greater, GreaterEq,
    Plus, Minus, Star, Slash, Percent,
    At, Amp, Pipe, Caret, Tilde, ShiftLeft, ShiftRight,
    AmpEqual, PipeEqual, CaretEqual, ShiftLeftEqual, ShiftRightEqual,

    // Literals/Identifiers
    Identifier,
    IntLiteral,
    FloatLiteral,
    StringLiteral,
    StringError,
    // F-string segments (PRD section 22 point 11): Start/Middle carry
    // literal text before an interpolation `{`, End carries the
    // final literal text. Expression tokens between segments are
    // ordinary tokens; the lexer tracks interpolation brace depth.
    FStringStart,
    FStringMiddle,
    FStringEnd,
    FStringError,
    CharLiteral,
    CharError,
    DocComment,
    CommentError,

    // Special
    Eof,
    Error
};

struct Token {
    TokenKind kind;
    std::string text;
    size_t line;
    size_t column;
    size_t length;
};

class Lexer {
public:
    explicit Lexer(std::string_view source);
    std::vector<Token> tokenize();

private:
    std::string_view source;
    size_t pos = 0;
    size_t line = 1;
    size_t column = 1;
    size_t braceDepth = 0;
    bool unterminatedBlockComment = false;
    size_t unterminatedBlockCommentLine = 1;
    size_t unterminatedBlockCommentColumn = 1;

    char peek() const;
    char peekAhead(size_t offset) const;
    char advance();
    bool isAtEnd() const;
    void skipWhitespace();
    bool skipBlockComment();
    Token readDocComment();

    Token readIdentifierOrKeyword();
    Token readNumber(bool allowFraction);
    Token readString();
    Token readFStringSegment(bool first);
    Token readChar();
    Token makeToken(
        TokenKind kind,
        std::string text,
        size_t startLine,
        size_t startColumn,
        size_t length) const;
};

} // namespace claw::frontend
