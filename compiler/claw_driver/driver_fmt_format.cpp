#include "claw_driver/driver_fmt_internal.h"

#include "claw_frontend/ast/builtin_type_names.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>


namespace claw::driver::fmt_detail {
namespace {

// ---------------------------------------------------------------------------
// Source scanning helpers. The formatter never rewrites the inside of a
// string, char, f-string, or comment: those spans are copied verbatim.
// ---------------------------------------------------------------------------

bool isIdentStart(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}
bool isIdentChar(char c) {
    return isIdentStart(c) || (c >= '0' && c <= '9');
}
bool isDigit(char c) { return c >= '0' && c <= '9'; }

// Index just past a quoted literal starting at `i` (source[i] is the
// quote), or source.size() when unterminated on this span. Escapes are
// skipped as pairs so an escaped quote never ends the literal.
size_t scanQuoted(std::string_view source, size_t i) {
    const char quote = source[i];
    size_t j = i + 1;
    while (j < source.size()) {
        if (source[j] == '\\' && j + 1 < source.size()) {
            j += 2;
            continue;
        }
        if (source[j] == quote) {
            return j + 1;
        }
        if (source[j] == '\n') {
            return j;
        }
        ++j;
    }
    return j;
}

// Index just past a (possibly nested) block comment starting at `i`,
// or source.size() when unterminated.
size_t scanBlockComment(std::string_view source, size_t i) {
    size_t depth = 0;
    size_t j = i;
    while (j < source.size()) {
        if (source[j] == '/' && j + 1 < source.size() && source[j + 1] == '*') {
            ++depth;
            j += 2;
        } else if (source[j] == '*' && j + 1 < source.size() && source[j + 1] == '/') {
            --depth;
            j += 2;
            if (depth == 0) {
                return j;
            }
        } else {
            ++j;
        }
    }
    return j;
}

// Index just past an f-string starting at `i` (source[i] == 'f',
// source[i + 1] == '"'). The whole literal, interpolations included,
// is one verbatim span: `{{`/`}}` are literal braces in text parts,
// and inside an interpolation nested strings, chars, f-strings, and
// comments cannot fake the closing brace.
size_t scanFString(std::string_view source, size_t i) {
    size_t j = i + 2;
    while (j < source.size()) {
        const char c = source[j];
        if (c == '\n') {
            return j;
        }
        if (c == '\\' && j + 1 < source.size()) {
            j += 2;
            continue;
        }
        if (c == '"') {
            return j + 1;
        }
        if (c == '{' && j + 1 < source.size() && source[j + 1] == '{') {
            j += 2;
            continue;
        }
        if (c == '}' && j + 1 < source.size() && source[j + 1] == '}') {
            j += 2;
            continue;
        }
        if (c == '{') {
            // Interpolation: scan code until the matching brace.
            size_t depth = 1;
            ++j;
            while (j < source.size() && depth > 0) {
                const char d = source[j];
                if (d == '\n') {
                    return j;
                }
                if (d == '"' || d == '\'') {
                    j = scanQuoted(source, j);
                    continue;
                }
                if (d == 'f' && j + 1 < source.size() && source[j + 1] == '"' &&
                    (j == 0 || !isIdentChar(source[j - 1]))) {
                    j = scanFString(source, j);
                    continue;
                }
                if (d == '/' && j + 1 < source.size() && source[j + 1] == '*') {
                    j = scanBlockComment(source, j);
                    continue;
                }
                if (d == '{') {
                    ++depth;
                } else if (d == '}') {
                    --depth;
                }
                ++j;
            }
            continue;
        }
        ++j;
    }
    return j;
}

// `claw fmt` writes builtin type/contract names in their lowercase
// surface form (ratified design decision, 2026-12-23): any casing of a builtin name in
// code (`Int32`, `INT32`, `Vec`, `Show`) becomes `int32` / `vec` /
// `show`, and a numeric literal suffix follows (`255_UInt8` ->
// `255_uint8`). Strings, char literals, f-strings, and comments are
// preserved byte for byte; user type names are not in the builtin
// table and never change. Callers parse-validate first, so this only
// ever runs on syntactically valid source.
std::string normalizeBuiltinTypeNames(const std::string& source) {
    std::string out;
    out.reserve(source.size());
    size_t i = 0;
    // Import paths and imported names keep their case exactly
    // (ratified design decision, 2026-12-23: the capital-import rule does not change),
    // so normalization pauses inside an import declaration: until
    // the end of the line, or the matching `}` of a brace import.
    bool inImport = false;
    bool importBraceSeen = false;
    int importBraceDepth = 0;
    char lastCodeChar = '\0';
    while (i < source.size()) {
        const char c = source[i];
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '/') {
            const size_t end = source.find('\n', i);
            const size_t stop = end == std::string::npos ? source.size() : end;
            out += source.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '*') {
            const size_t stop = scanBlockComment(source, i);
            out += source.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (c == 'f' && i + 1 < source.size() && source[i + 1] == '"' &&
            (i == 0 || !isIdentChar(source[i - 1]))) {
            const size_t stop = scanFString(source, i);
            out += source.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t stop = scanQuoted(source, i);
            out += source.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (isIdentStart(c)) {
            size_t j = i;
            while (j < source.size() && isIdentChar(source[j])) {
                ++j;
            }
            const std::string word = source.substr(i, j - i);
            if (!inImport && word == "import") {
                inImport = true;
                importBraceSeen = false;
                importBraceDepth = 0;
            }
            if (!inImport) {
                if (const auto canonical =
                        claw::frontend::canonicalBuiltinTypeName(word)) {
                    out += *claw::frontend::builtinTypeSurfaceName(*canonical);
                } else {
                    out += word;
                }
            } else {
                out += word;
            }
            lastCodeChar = word.back();
            i = j;
            continue;
        }
        if (isDigit(c)) {
            size_t j = i;
            while (j < source.size() &&
                   (isIdentChar(source[j]) || source[j] == '.')) {
                // A '.' only continues the literal when a digit
                // follows (1.25), never a member access (1.to) or
                // a range (1..10).
                if (source[j] == '.' &&
                    (j + 1 >= source.size() || !isDigit(source[j + 1]))) {
                    break;
                }
                ++j;
            }
            std::string literal = source.substr(i, j - i);
            const size_t underscore =
                inImport ? std::string::npos : literal.rfind('_');
            if (underscore != std::string::npos && underscore + 1 < literal.size()) {
                const std::string suffix = literal.substr(underscore + 1);
                if (const auto canonical =
                        claw::frontend::canonicalBuiltinTypeName(suffix)) {
                    literal = literal.substr(0, underscore + 1) +
                              *claw::frontend::builtinTypeSurfaceName(
                                  *canonical);
                }
            }
            out += literal;
            lastCodeChar = literal.back();
            i = j;
            continue;
        }
        if (inImport) {
            if (c == '{') {
                importBraceSeen = true;
                ++importBraceDepth;
            } else if (c == '}' && importBraceSeen &&
                       --importBraceDepth == 0) {
                inImport = false;
            } else if (c == '\n' && !importBraceSeen &&
                       lastCodeChar != '.') {
                inImport = false;
            }
        }
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            lastCodeChar = c;
        }
        out += c;
        ++i;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Token-aware spacing. Authored line breaks are preserved (fmt does not
// reflow statements); inside a line, spacing follows the dominant
// fixture/docs style: `fn main() -> int32 {`, `val x = 1`,
// `println(x)`, `vec[int32]`, `Point { x: 1 }`, `0..10`, `|x| x * 2`,
// `a | b`, `import src.lib.{ a, b }`. Only whitespace between tokens
// changes, so semantics cannot change; the caller additionally
// re-parses the formatted output before writing anything.
// ---------------------------------------------------------------------------

enum class TokKind { Word, Number, Literal, BlockComment, LineComment, Punct };

struct Tok {
    std::string text;
    TokKind kind = TokKind::Punct;
    bool unary = false;       // prefix `-` / `~`
    int pipeRole = 0;         // 1 = closure open, 2 = closure close, 3 = `||`
};

bool isKeyword(const std::string& word) {
    static const char* const keywords[] = {
        "fn", "val", "var", "return", "if", "else", "loop", "scan",
        "stop", "skip", "shape", "choice", "view", "scope", "import",
        "share", "super", "as", "over", "pick", "raw", "and", "or",
        "not", "in", "ref", "mut", "try", "foreign", "static",
        "contract", "implements", "with", "self", "true", "false", "is",
    };
    for (const char* keyword : keywords) {
        if (word == keyword) {
            return true;
        }
    }
    return false;
}

// A previous token that ends a value: a following `-`/`|` is binary,
// a following `(`/`[` is a call/index. `self`/`true`/`false`/`super`
// are values despite being keywords; other keywords are not.
bool endsValue(const Tok& tok) {
    if (tok.kind == TokKind::Number || tok.kind == TokKind::Literal) {
        return true;
    }
    if (tok.kind == TokKind::Word) {
        if (!isKeyword(tok.text)) {
            return true;
        }
        return tok.text == "self" || tok.text == "true" ||
               tok.text == "false" || tok.text == "super";
    }
    if (tok.kind == TokKind::Punct) {
        // Closure bars do not end a value here: what follows a close
        // bar is the closure body (`|x| -x`, `|x| |y| x`), never a
        // binary operator applied to the closure itself.
        return tok.text == ")" || tok.text == "]" || tok.text == "}";
    }
    return false;
}

bool isBinaryOperator(const Tok& tok) {
    if (tok.kind != TokKind::Punct || tok.unary || tok.pipeRole != 0) {
        return false;
    }
    static const char* const operators[] = {
        "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=",
        "==", "!=", "<", "<=", ">", ">=", "+", "-", "*", "/", "%",
        "&", "|", "^", "<<", ">>", "->",
    };
    for (const char* op : operators) {
        if (tok.text == op) {
            return true;
        }
    }
    return false;
}

// Whether one space goes between two adjacent tokens on a line.
bool spaceBetween(const Tok& prev, const Tok& cur) {
    if (cur.kind == TokKind::LineComment) {
        return true;
    }
    // Glued closers and postfix punctuation.
    if (cur.kind == TokKind::Punct &&
        (cur.text == ")" || cur.text == "]" || cur.text == "," ||
         cur.text == "." || cur.text == ".." || cur.text == "..=" ||
         cur.text == ":")) {
        return false;
    }
    if (cur.pipeRole == 2) { // closure close bar glues to last parameter
        return false;
    }
    // Nothing glues after an opener, member dot, range, annotation,
    // prefix operator, or closure open bar.
    if (prev.kind == TokKind::Punct &&
        (prev.text == "(" || prev.text == "[" || prev.text == "." ||
         prev.text == ".." || prev.text == "..=" || prev.text == "@" ||
         prev.unary || prev.pipeRole == 1)) {
        return false;
    }
    if (cur.text == "{" && prev.text == ".") {
        return false; // import src.lib.{ a, b }
    }
    if (cur.text == "}" && prev.text == "{") {
        return false; // empty block / shape / import braces
    }
    if (cur.text == "(") {
        // Call or fn-type parenthesis glues to its head; a grouped
        // expression after a keyword or operator keeps its space.
        if (prev.kind == TokKind::Word &&
            (!isKeyword(prev.text) || prev.text == "fn")) {
            return false;
        }
        if (prev.text == ")" || prev.text == "]") {
            return false;
        }
        return true;
    }
    if (cur.text == "[") {
        // Index, generic arguments, vec literal, and ref[s] glue to
        // their head; an array literal after `=`/`,`/`return` does not.
        if (prev.kind == TokKind::Word &&
            (!isKeyword(prev.text) || prev.text == "ref")) {
            return false;
        }
        if (prev.kind == TokKind::Number || prev.kind == TokKind::Literal ||
            prev.text == ")" || prev.text == "]") {
            return false;
        }
        return true;
    }
    if (cur.pipeRole == 1 || cur.pipeRole == 3) {
        // Closure bars glue only after `(` / `[` (handled above).
        return true;
    }
    if (isBinaryOperator(prev) || isBinaryOperator(cur)) {
        return true;
    }
    if (cur.unary) {
        return true; // `return -1`, `= -1`, `, -1` (openers handled above)
    }
    // Word/literal adjacency, `} else`, `{ x: 1 }`, comment spacing,
    // and every remaining pair take one space.
    return true;
}


// Mirrors the parser's `move` closure lookahead: `move |x| ...`,
// `move |x, y| ...`, and `move || ...` are closures, while
// `move | 3` is bitwise-or on an ordinary variable named `move`.
// `i` is the index of the pipe.
bool moveClosureAhead(std::string_view line, size_t i) {
    size_t j = i + 1;
    while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) {
        ++j;
    }
    if (j >= line.size()) {
        return true; // parameter list wraps to the next line
    }
    if (line[j] == '|') {
        return true;
    }
    if (!isIdentStart(line[j])) {
        return false;
    }
    while (j < line.size() && isIdentChar(line[j])) {
        ++j;
    }
    while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) {
        ++j;
    }
    return j >= line.size() || line[j] == '|' || line[j] == ',' ||
           line[j] == ':';
}

// Splits one line into tokens. `inClosureParams` and the previous
// code token carry across lines so a closure parameter list or a
// unary operator at a line start is classified correctly. A block
// comment that does not end on this line sets `blockCommentDepth`
// and consumes the rest of the line verbatim.
std::vector<Tok> tokenizeLine(std::string_view line, const Tok* prevCode,
                              bool& inClosureParams, int& blockCommentDepth) {
    std::vector<Tok> tokens;
    // Copy, not a pointer into `tokens`: push_back may reallocate.
    std::optional<Tok> prev;
    if (prevCode != nullptr) {
        prev = *prevCode;
    }
    size_t i = 0;
    auto push = [&](Tok tok) {
        if (tok.kind != TokKind::LineComment &&
            tok.kind != TokKind::BlockComment) {
            prev = tok;
        }
        tokens.push_back(std::move(tok));
    };
    while (i < line.size()) {
        const char c = line[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            push(Tok{std::string(line.substr(i)), TokKind::LineComment, false, 0});
            break;
        }
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '*') {
            const size_t stop = scanBlockComment(line, i);
            if (stop >= line.size()) {
                // Unterminated on this line: count the open depth so
                // following lines stay verbatim until it closes.
                int depth = 0;
                for (size_t j = i; j + 1 < line.size();) {
                    if (line[j] == '/' && line[j + 1] == '*') {
                        ++depth;
                        j += 2;
                    } else if (line[j] == '*' && line[j + 1] == '/') {
                        --depth;
                        j += 2;
                    } else {
                        ++j;
                    }
                }
                blockCommentDepth = depth;
            }
            push(Tok{std::string(line.substr(i, stop - i)),
                     TokKind::BlockComment, false, 0});
            i = stop;
            continue;
        }
        if (c == 'f' && i + 1 < line.size() && line[i + 1] == '"' &&
            (i == 0 || !isIdentChar(line[i - 1]))) {
            const size_t stop = scanFString(line, i);
            push(Tok{std::string(line.substr(i, stop - i)), TokKind::Literal,
                     false, 0});
            i = stop;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t stop = scanQuoted(line, i);
            push(Tok{std::string(line.substr(i, stop - i)), TokKind::Literal,
                     false, 0});
            i = stop;
            continue;
        }
        if (isIdentStart(c)) {
            size_t j = i;
            while (j < line.size() && isIdentChar(line[j])) {
                ++j;
            }
            push(Tok{std::string(line.substr(i, j - i)), TokKind::Word, false, 0});
            i = j;
            continue;
        }
        if (isDigit(c)) {
            size_t j = i;
            while (j < line.size()) {
                const char d = line[j];
                if (isIdentChar(d)) {
                    ++j;
                    continue;
                }
                if (d == '.' && j + 1 < line.size() && isDigit(line[j + 1])) {
                    ++j;
                    continue;
                }
                if ((d == '+' || d == '-') && j > i &&
                    (line[j - 1] == 'e' || line[j - 1] == 'E')) {
                    ++j;
                    continue;
                }
                break;
            }
            push(Tok{std::string(line.substr(i, j - i)), TokKind::Number,
                     false, 0});
            i = j;
            continue;
        }
        // Punctuation, longest match first.
        static const char* const multi[] = {
            "..=", "<<=", ">>=", "->", "==", "!=", "<=", ">=", "+=", "-=",
            "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "..",
        };
        std::string text(1, c);
        for (const char* op : multi) {
            const std::string_view candidate(op);
            if (line.substr(i, candidate.size()) == candidate) {
                text = std::string(candidate);
                break;
            }
        }
        Tok tok{text, TokKind::Punct, false, 0};
        if ((text == "-" || text == "~") &&
            (!prev.has_value() || !endsValue(*prev))) {
            tok.unary = true;
        }
        if (text == "|") {
            if (inClosureParams) {
                tok.pipeRole = 2;
                inClosureParams = false;
            } else if (!prev.has_value() || !endsValue(*prev) ||
                       (prev->kind == TokKind::Word && prev->text == "move" &&
                        moveClosureAhead(line, i))) {
                // `||` with nothing between the bars is an empty
                // parameter list, one glued token.
                size_t j = i + 1;
                while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) {
                    ++j;
                }
                if (j < line.size() && line[j] == '|' &&
                    !(j + 1 < line.size() && line[j + 1] == '=')) {
                    tok.text = "||";
                    tok.pipeRole = 3;
                    push(std::move(tok));
                    i = j + 1;
                    continue;
                }
                tok.pipeRole = 1;
                inClosureParams = true;
            }
        }
        push(std::move(tok));
        i += text.size();
    }
    return tokens;
}

// Lays out normalized source: 4-space indent per brace/paren/bracket
// level, one extra level for a continuation line outside brackets,
// at most one blank line between lines, exactly one trailing
// newline. Lines inside a multi-line block comment are verbatim.
std::string layoutSource(const std::string& source) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= source.size()) {
        const size_t end = source.find('\n', start);
        std::string line = source.substr(
            start, end == std::string::npos ? std::string::npos : end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }

    std::vector<std::string> out;
    int braceDepth = 0;
    int parenDepth = 0;
    int bracketDepth = 0;
    int blockCommentDepth = 0;
    bool inClosureParams = false;
    bool pendingBlank = false;
    bool prevContinuation = false;
    std::optional<Tok> prevCode;

    auto joinTokens = [](const std::vector<Tok>& tokens) {
        std::string joined;
        for (size_t k = 0; k < tokens.size(); ++k) {
            if (k > 0 && spaceBetween(tokens[k - 1], tokens[k])) {
                joined += ' ';
            }
            joined += tokens[k].text;
        }
        return joined;
    };
    auto accountTokens = [&](const std::vector<Tok>& tokens) {
        const Tok* lastCode = nullptr;
        for (const Tok& tok : tokens) {
            if (tok.kind == TokKind::Punct) {
                if (tok.text == "{") ++braceDepth;
                else if (tok.text == "}") braceDepth = std::max(0, braceDepth - 1);
                else if (tok.text == "(") ++parenDepth;
                else if (tok.text == ")") parenDepth = std::max(0, parenDepth - 1);
                else if (tok.text == "[") ++bracketDepth;
                else if (tok.text == "]") bracketDepth = std::max(0, bracketDepth - 1);
            }
            if (tok.kind != TokKind::LineComment &&
                tok.kind != TokKind::BlockComment) {
                lastCode = &tok;
            }
        }
        if (lastCode != nullptr) {
            prevCode = *lastCode;
            prevContinuation =
                isBinaryOperator(*lastCode) || lastCode->unary ||
                lastCode->text == "." || lastCode->pipeRole != 0 ||
                (lastCode->kind == TokKind::Word &&
                 (lastCode->text == "and" || lastCode->text == "or" ||
                  lastCode->text == "as" || lastCode->text == "is" ||
                  lastCode->text == "over"));
        }
    };

    for (const std::string& line : lines) {
        if (blockCommentDepth > 0) {
            // Verbatim until the comment closes; code after the
            // closing `*/` on the same line is formatted normally.
            size_t i = 0;
            while (i < line.size() && blockCommentDepth > 0) {
                if (line[i] == '/' && i + 1 < line.size() && line[i + 1] == '*') {
                    ++blockCommentDepth;
                    i += 2;
                } else if (line[i] == '*' && i + 1 < line.size() &&
                           line[i + 1] == '/') {
                    --blockCommentDepth;
                    i += 2;
                } else {
                    ++i;
                }
            }
            if (blockCommentDepth > 0) {
                out.push_back(line);
                pendingBlank = false;
                continue;
            }
            const std::string prefix = line.substr(0, i);
            int nestedDepth = 0;
            const std::vector<Tok> rest = tokenizeLine(
                std::string_view(line).substr(i),
                prevCode.has_value() ? &*prevCode : nullptr,
                inClosureParams, nestedDepth);
            blockCommentDepth = nestedDepth;
            if (rest.empty()) {
                out.push_back(prefix);
            } else {
                const Tok comment{"/*...*/", TokKind::BlockComment, false, 0};
                out.push_back(prefix +
                              (spaceBetween(comment, rest.front()) ? " " : "") +
                              joinTokens(rest));
                accountTokens(rest);
            }
            pendingBlank = false;
            continue;
        }

        int nestedDepth = 0;
        const std::vector<Tok> tokens = tokenizeLine(
            line, prevCode.has_value() ? &*prevCode : nullptr,
            inClosureParams, nestedDepth);
        blockCommentDepth = nestedDepth;
        if (tokens.empty()) {
            pendingBlank = !out.empty();
            continue;
        }
        if (pendingBlank && !out.empty() && !out.back().empty()) {
            out.push_back("");
        }
        pendingBlank = false;

        int leadingClosers = 0;
        for (const Tok& tok : tokens) {
            if (tok.kind == TokKind::Punct &&
                (tok.text == "}" || tok.text == ")" || tok.text == "]")) {
                ++leadingClosers;
            } else {
                break;
            }
        }
        const int depth = braceDepth + parenDepth + bracketDepth;
        int useDepth = depth - std::min(leadingClosers, depth);
        const Tok& first = tokens.front();
        if (leadingClosers == 0 && parenDepth + bracketDepth == 0 &&
            (prevContinuation || first.text == "." ||
             isBinaryOperator(first))) {
            ++useDepth;
        }
        out.push_back(std::string(static_cast<size_t>(std::max(0, useDepth)) * 4,
                                  ' ') +
                      joinTokens(tokens));
        accountTokens(tokens);
    }

    while (!out.empty() && out.back().empty()) {
        out.pop_back();
    }
    std::string result;
    for (const std::string& line : out) {
        result += line;
        result += '\n';
    }
    return result;
}

} // namespace

std::string formatSource(const std::string& source) {
    return layoutSource(normalizeBuiltinTypeNames(source));
}


} // namespace claw::driver::fmt_detail
