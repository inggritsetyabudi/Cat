#pragma once

#include "claw_frontend/ast/ast.h"

#include <string_view>
#include <vector>
#include <optional>

namespace claw::frontend {

class Parser {
public:
    explicit Parser(std::vector<Token> tokens);
    std::unique_ptr<ModuleDecl> parseFile();

private:
    std::vector<Token> tokens;
    size_t pos = 0;
    std::vector<Diagnostic> diagnostics;
    int nestingDepth = 0;
    bool fatalError = false;
    // In a block header (`if`/`loop`/`scan`/`pick` scrutinee) a
    // following `{` starts the block, so a shape literal may not
    // start there: `pick value {}` is an empty pick, not a pick of
    // the empty shape literal `value {}`. Nested positions (call
    // arguments, index, parentheses, array elements, shape fields)
    // reset the suppression. RAII so recovery paths restore it.
    int suppressShapeLiteralDepth = 0;
    struct SuppressShapeLiteralGuard {
        Parser& parser;
        explicit SuppressShapeLiteralGuard(Parser& owner) : parser(owner) {
            ++parser.suppressShapeLiteralDepth;
        }
        ~SuppressShapeLiteralGuard() { --parser.suppressShapeLiteralDepth; }
        SuppressShapeLiteralGuard(const SuppressShapeLiteralGuard&) = delete;
        SuppressShapeLiteralGuard& operator=(const SuppressShapeLiteralGuard&) = delete;
    };
    struct AllowShapeLiteralGuard {
        Parser& parser;
        int saved;
        explicit AllowShapeLiteralGuard(Parser& owner)
            : parser(owner), saved(owner.suppressShapeLiteralDepth) {
            parser.suppressShapeLiteralDepth = 0;
        }
        ~AllowShapeLiteralGuard() { parser.suppressShapeLiteralDepth = saved; }
        AllowShapeLiteralGuard(const AllowShapeLiteralGuard&) = delete;
        AllowShapeLiteralGuard& operator=(const AllowShapeLiteralGuard&) = delete;
    };

    // Recursion guard: deeply nested source (generated code, fuzz
    // input) must be rejected with a diagnostic, never overflow the
    // compiler stack. RAII so recovery paths restore the depth.
    struct DepthGuard {
        Parser& parser;
        explicit DepthGuard(Parser& owner) : parser(owner) {
            if (++parser.nestingDepth > 256) {
                --parser.nestingDepth;
                parser.fatalError = true;
                parser.failAtCurrent("Source nesting is too deep (limit 256); split the expression, type, or block into smaller pieces.");
            }
        }
        ~DepthGuard() { --parser.nestingDepth; }
        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;
    };

    const Token& peek() const;
    const Token& previous() const;
    Token advance();
    bool check(TokenKind kind) const;
    bool checkAhead(size_t offset, TokenKind kind) const;
    bool match(TokenKind kind);
    const Token& consumeToken(TokenKind kind, const std::string& message);
    const Token& consumeNameToken(const std::string& message);
    void consume(TokenKind kind, const std::string& message);
    bool isAtEnd() const;
    bool isNameToken(TokenKind kind) const;
    bool matchNameOrKeyword();
    bool isTopLevelRecoveryPoint(TokenKind kind) const;
    bool isStatementRecoveryPoint(TokenKind kind) const;
    void recordDiagnostic(const DiagnosticError& error);
    void synchronizeTopLevel();
    void synchronizeStatement();
    SourceSpan spanFromToken(const Token& token) const;
    [[noreturn]] void failAtCurrent(const std::string& message);
    [[noreturn]] void failAt(const Token& token, const std::string& message);
    [[noreturn]] void failAtSpan(SourceSpan span, const std::string& message);

    ImportDecl parseImportDeclaration();
    ImportItem parseImportItem();
    void parseTypeParameterList(std::vector<std::string>* out);
    std::vector<std::unique_ptr<TypeNode>> parseBracketTypeArguments(bool allowIntegerConst = false);

    std::unique_ptr<Decl> parseDeclaration();
    // Leading `@name` annotations (PRD section 15 closed list:
    // constructor/test/deprecated). Unknown names, arguments, and
    // duplicates are parse errors, never ignored.
    std::vector<Annotation> parseAnnotations();
    void validateAnnotations(
        const std::vector<Annotation>& annotations, const std::string& targetKind);
    // Extra declarations synthesized while parsing (the
    // `@constructor` generated `implements` block); parseFile drains
    // them right after the declaration that produced them.
    std::vector<std::unique_ptr<Decl>> pendingDecls;
    // The module's warning list while parseFile runs, so a
    // `///` inside an `implements` block can warn in source
    // order (non-share method, orphan) exactly like a top-level
    // documentation comment does.
    std::vector<Diagnostic>* activeDocWarnings = nullptr;
    // Consume a run of `///` lines into `documentation`
    // (appending with a newline when a run was already
    // collected, e.g. annotations between two runs above one
    // method). Returns whether any line was consumed; `span`
    // keeps the first line's span.
    bool collectDocumentation(
        std::optional<std::string>& documentation,
        SourceSpan& span);
    // `allowGeneric` is true only for a top-level `fn`: generic
    // methods are not part of the decided surface, so a method
    // `fn m[T](...)` is rejected by name instead of misparsed.
    std::unique_ptr<FnDecl> parseFnDeclaration(bool allowGeneric = true);
    // The `with T: Show, U: Default` bound clause (PRD section 22
    // point 1), parsed after the parameter list. The caller has
    // already matched `with`.
    std::vector<TypeBound> parseBoundClause();
    std::unique_ptr<ShapeDecl> parseShapeDeclaration(bool isViewShape = false);
    std::unique_ptr<ChoiceDecl> parseChoiceDeclaration();
    std::unique_ptr<ImplementsDecl> parseImplementsDeclaration();
    std::unique_ptr<ContractDecl> parseContractDeclaration();
    std::unique_ptr<TypeNode> parseType();
    // A dotted name in a type position (`api.Point`,
    // `work.src.api.Point`) is not a Cat type spelling: types are
    // imported by name and written bare. Reject it by name with
    // that tutor instead of failing on the '.' generically. No-op
    // when no '.' follows the first name.
    void rejectQualifiedTypeName(const Token& firstToken,
                                 const std::string& firstName);

    std::unique_ptr<BlockStmt> parseBlock();
    std::unique_ptr<Stmt> parseStatement();
    std::unique_ptr<ReturnStmt> parseReturn();
    std::unique_ptr<Stmt> parseBinding(bool isMutable);
    std::unique_ptr<IfStmt> parseIf();
    std::unique_ptr<LoopStmt> parseLoop();
    std::unique_ptr<ScanStmt> parseScan();
    std::unique_ptr<ScopeStmt> parseScope();
    std::unique_ptr<PickStmt> parsePick();
    // PRD section 4 pattern grammar. `allowVariant` is false for tuple
    // destructuring bindings, where only tuple/binding/wildcard
    // patterns are supported.
    std::unique_ptr<PickPattern> parsePickPattern(bool allowVariant = true);
    PickBranch parsePickBranch();

    std::unique_ptr<IfExpr> parseIfExpression();
    std::unique_ptr<PickExpr> parsePickExpression();

    std::unique_ptr<Expr> parseExpression(int minBindingPower = 0);
    std::unique_ptr<Expr> parseBlockHeaderExpression();
    std::unique_ptr<Expr> parseUnary();
    std::unique_ptr<Expr> parsePostfix();
    std::unique_ptr<Expr> parsePrimary();
    std::unique_ptr<Expr> parseClosure(bool isMove, SourceSpan span);
    std::unique_ptr<Expr> parseFString();
    std::unique_ptr<ShapeInitExpr> parseShapeInitExpr(std::string name, std::string scopeName, SourceSpan span);
};

} // namespace claw::frontend
