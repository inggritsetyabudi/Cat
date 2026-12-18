#pragma once

#include "frontend/ast/ast.h"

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

    ImportDecl parseImportDeclaration();
    ImportItem parseImportItem();
    void parseTypeParameterList(std::vector<std::string>* out);
    std::vector<std::unique_ptr<TypeNode>> parseBracketTypeArguments();

    std::unique_ptr<Decl> parseDeclaration();
    std::unique_ptr<FnDecl> parseFnDeclaration();
    std::unique_ptr<ShapeDecl> parseShapeDeclaration(bool isViewShape = false);
    std::unique_ptr<ChoiceDecl> parseChoiceDeclaration();
    std::unique_ptr<ImplementsDecl> parseImplementsDeclaration();
    std::unique_ptr<ContractDecl> parseContractDeclaration();
    std::unique_ptr<TypeNode> parseType();

    std::unique_ptr<BlockStmt> parseBlock();
    std::unique_ptr<Stmt> parseStatement();
    std::unique_ptr<ReturnStmt> parseReturn();
    std::unique_ptr<Stmt> parseBinding(bool isMutable);
    std::unique_ptr<IfStmt> parseIf();
    std::unique_ptr<LoopStmt> parseLoop();
    std::unique_ptr<ScanStmt> parseScan();
    std::unique_ptr<ScopeStmt> parseScope();
    std::unique_ptr<PickStmt> parsePick();
    std::unique_ptr<PickPattern> parsePickPattern();

    std::unique_ptr<IfExpr> parseIfExpression();
    std::unique_ptr<PickExpr> parsePickExpression();

    std::unique_ptr<Expr> parseExpression(int minBindingPower = 0);
    std::unique_ptr<Expr> parseUnary();
    std::unique_ptr<Expr> parsePostfix();
    std::unique_ptr<Expr> parsePrimary();
    std::unique_ptr<ShapeInitExpr> parseShapeInitExpr(std::string name, std::string scopeName, SourceSpan span);
};

} // namespace claw::frontend
