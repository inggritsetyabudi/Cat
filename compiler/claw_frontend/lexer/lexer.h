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
    KwAs, KwOver, KwPick, KwRaw, KwAnd, KwOr, KwNot, KwIn,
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
    // One entry per open brace: whether that brace opened a
    // declaration body whose members can carry documentation
    // (`implements` methods, `contract` methods, `shape`
    // fields, `choice` variants). A `///` documentation
    // comment is a token only where it can attach -- at top
    // level (depth 0) and directly inside such a body
    // (depth 1, above a member); everywhere else (a method
    // body, a nested block) it stays an ordinary line
    // comment, exactly as before member documentation existed.
    std::vector<bool> braceIsDocBlock;
    // Set by a top-level `implements`/`contract`/`shape`/
    // `choice` keyword; the next `{` consumes it and opens
    // the member body.
    bool pendingDocBlock = false;
    bool unterminatedBlockComment = false;
    size_t unterminatedBlockCommentLine = 1;
    size_t unterminatedBlockCommentColumn = 1;
    // First invalid UTF-8 byte found inside a comment (line,
    // block, or doc). Cat source is UTF-8 including comments;
    // tokenize() surfaces this as one Error token instead of
    // silently skipping the bytes (integration batch 31).
    bool invalidUtf8InComment = false;
    size_t invalidUtf8Line = 1;
    size_t invalidUtf8Column = 1;
    std::string invalidUtf8Text;

    char peek() const;
    char peekAhead(size_t offset) const;
    char advance();
    bool isAtEnd() const;
    void skipWhitespace();
    bool skipBlockComment();
    // Consume one comment character, validating UTF-8:
    // a valid scalar is consumed whole, an invalid byte is
    // recorded once for tokenize() to surface as an Error.
    void consumeCommentChar();
    // Whether a `///` here can attach to a declaration (top
    // level) or a member (directly inside a declaration
    // body).
    bool documentationCommentAllowed() const;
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
