#include "frontend/parser/parser_internal.h"

#include <utility>

namespace claw::frontend {

using namespace parser_detail;

std::unique_ptr<BlockStmt> Parser::parseBlock() {
    DepthGuard guard(*this);
    const Token& openBrace = consumeToken(TokenKind::LBrace, "Expected '{' to start block");
    auto block = std::make_unique<BlockStmt>();
    block->span = spanFromToken(openBrace);

    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        const size_t before = pos;
        try {
            block->statements.push_back(parseStatement());
        } catch (const DiagnosticError& error) {
            if (fatalError) throw;
            recordDiagnostic(error);
            if (fatalError) {
                throw DiagnosticError("Parsing failed with " + std::to_string(diagnostics.size()) + " errors.", diagnostics);
            }
            synchronizeStatement();
            // Recovery must always make progress: an error raised at a
            // recovery-point token (e.g. `fn` inside a block) would
            // otherwise loop forever re-parsing the same token.
            if (pos == before && !isAtEnd()) {
                advance();
            }
        }
    }

    consume(TokenKind::RBrace, "Expected '}' to end block");
    return block;
}

std::unique_ptr<Stmt> Parser::parseStatement() {
    if (match(TokenKind::KwVal)) return parseBinding(false);
    if (match(TokenKind::KwVar)) return parseBinding(true);
    if (match(TokenKind::KwReturn)) return parseReturn();
    if (check(TokenKind::KwIf) || check(TokenKind::KwPick)) {
        auto expr = parseExpression();
        auto stmt = std::make_unique<ExprStmt>();
        stmt->span = expr->span;
        stmt->expr = std::move(expr);
        return stmt;
    }
    if (match(TokenKind::KwLoop)) return parseLoop();
    if (match(TokenKind::KwScan)) return parseScan();
    if (match(TokenKind::KwScope)) return parseScope();
    if (match(TokenKind::KwStop)) {
        auto stmt = std::make_unique<StopStmt>();
        stmt->span = spanFromToken(previous());
        return stmt;
    }
    if (match(TokenKind::KwSkip)) {
        auto stmt = std::make_unique<SkipStmt>();
        stmt->span = spanFromToken(previous());
        return stmt;
    }
    if (match(TokenKind::KwRaw)) {
        auto raw = std::make_unique<RawStmt>();
        raw->span = spanFromToken(previous());
        raw->body = parseBlock();
        return raw;
    }

    auto expr = parseExpression();
    if (match(TokenKind::Equal) || match(TokenKind::PlusEqual) ||
        match(TokenKind::MinusEqual) || match(TokenKind::StarEqual) ||
        match(TokenKind::SlashEqual) || match(TokenKind::PercentEqual)) {
        auto assign = std::make_unique<AssignStmt>();
        assign->span = expr->span;
        assign->op = previous().text;
        assign->target = std::move(expr);
        assign->value = parseExpression();
        return assign;
    }

    auto stmt = std::make_unique<ExprStmt>();
    stmt->span = expr->span;
    stmt->expr = std::move(expr);
    return stmt;
}

std::unique_ptr<ReturnStmt> Parser::parseReturn() {
    auto returnStmt = std::make_unique<ReturnStmt>();
    returnStmt->span = spanFromToken(previous());
    if (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
        returnStmt->value = parseExpression();
    }
    return returnStmt;
}

std::unique_ptr<Stmt> Parser::parseBinding(bool isMutable) {
    const SourceSpan bindingSpan = spanFromToken(previous());
    if (check(TokenKind::LParen)) {
        if (isMutable) {
            failAtCurrent("Tuple destructuring is currently supported only for `val` bindings.");
        }

        auto tuplePattern = parsePickPattern();
        if (check(TokenKind::Colon)) {
            failAtCurrent("Tuple destructuring type annotations are not supported; annotate the source tuple instead.");
        }
        if (!match(TokenKind::Equal)) {
            failAtCurrent("Tuple destructuring requires an initializer.");
        }
        if (check(TokenKind::KwTry)) {
            failAtCurrent("Tuple destructuring with `try` is not supported; bind the `try` result first.");
        }

        auto binding = std::make_unique<BindingStmt>();
        binding->span = bindingSpan;
        binding->tuplePattern = std::move(tuplePattern);
        binding->value = parseExpression();
        return binding;
    }
    consumeNameToken("Expected variable name");
    const std::string bindingName = previous().text;

    std::unique_ptr<TypeNode> bindingType;
    if (match(TokenKind::Colon)) {
        bindingType = parseType();
    }

    if (match(TokenKind::Equal)) {
        if (match(TokenKind::KwTry)) {
            auto stmt = std::make_unique<TryStmt>();
            stmt->span = bindingSpan;
            stmt->isMutable = isMutable;
            stmt->name = bindingName;
            stmt->type = std::move(bindingType);
            stmt->expr = parseExpression();

            if (match(TokenKind::KwElse)) {
                consumeNameToken("Expected failure binding name after 'else'");
                stmt->failName = previous().text;
                stmt->failBlock = parseBlock();
            } else {
                stmt->autoPropagate = true;
            }
            return stmt;
        }

        auto binding = std::make_unique<BindingStmt>();
        binding->span = bindingSpan;
        binding->isMutable = isMutable;
        binding->name = bindingName;
        binding->type = std::move(bindingType);
        binding->value = parseExpression();
        return binding;
    }

    auto binding = std::make_unique<BindingStmt>();
    binding->span = bindingSpan;
    binding->isMutable = isMutable;
    binding->name = bindingName;
    binding->type = std::move(bindingType);
    return binding;
}

std::unique_ptr<IfStmt> Parser::parseIf() {
    auto stmt = std::make_unique<IfStmt>();
    stmt->span = spanFromToken(previous());
    stmt->condition = parseBlockHeaderExpression();
    stmt->thenBlock = parseBlock();

    if (match(TokenKind::KwElse)) {
        stmt->elseBlock = parseBlock();
    }

    return stmt;
}

std::unique_ptr<LoopStmt> Parser::parseLoop() {
    auto stmt = std::make_unique<LoopStmt>();
    stmt->span = spanFromToken(previous());

    if (!check(TokenKind::LBrace)) {
        stmt->condition = parseBlockHeaderExpression();
    }
    stmt->body = parseBlock();
    return stmt;
}

std::unique_ptr<ScanStmt> Parser::parseScan() {
    auto stmt = std::make_unique<ScanStmt>();
    stmt->span = spanFromToken(previous());
    consumeNameToken("Expected iteration variable name");
    stmt->itemName = previous().text;
    if (match(TokenKind::Comma)) {
        consumeNameToken("Expected scan index variable name after ','");
        stmt->indexName = previous().text;
    }
    consume(TokenKind::KwOver, "Expected 'over' after scan variable");
    stmt->iterable = parseBlockHeaderExpression();
    stmt->body = parseBlock();
    return stmt;
}

std::unique_ptr<ScopeStmt> Parser::parseScope() {
    auto stmt = std::make_unique<ScopeStmt>();
    stmt->span = spanFromToken(previous());
    consumeNameToken("Expected scope name after 'scope'");
    stmt->name = previous().text;
    stmt->body = parseBlock();
    return stmt;
}

std::unique_ptr<PickStmt> Parser::parsePick() {
    auto stmt = std::make_unique<PickStmt>();
    stmt->span = spanFromToken(previous());
    stmt->value = parseBlockHeaderExpression();

    consume(TokenKind::LBrace, "Expected '{' to start pick block");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        PickBranch branch;
        if (check(TokenKind::LParen)) {
            branch.tuplePattern = parsePickPattern();
            branch.span = branch.tuplePattern->span;
            collectPickPatternBindings(branch.tuplePattern.get(), branch.bindings);
        } else {
            if (check(TokenKind::IntLiteral) || check(TokenKind::FloatLiteral) ||
                check(TokenKind::StringLiteral) || check(TokenKind::CharLiteral)) {
                failAtCurrent(
                    "Literal patterns are not supported yet: a `pick` branch is a variant tag, "
                    "'_', or a tuple pattern today. Hint: bind the value first and "
                    "compare it with `if` inside the branch body.");
            }
            if (!matchNameOrKeyword()) {
                failAtCurrent("Expected variant tag, '_' or tuple pattern in pick branch");
            }
            branch.span = spanFromToken(previous());
            branch.tag = previous().text;

            if (match(TokenKind::LParen)) {
                if (!check(TokenKind::RParen)) {
                    do {
                        if (check(TokenKind::LParen)) {
                            failAtCurrent(
                                "Nested tuple patterns in a `pick` branch payload are not supported yet: "
                                "a payload binds a name or '_' today. Hint: bind the payload "
                                "first, then destructure it inside the branch body.");
                        }
                        consumeNameToken("Expected binding name");
                        branch.bindings.push_back(previous().text);
                        if (check(TokenKind::LParen)) {
                            failAtCurrent(
                                "Nested choice patterns are not supported yet: a `pick` branch payload "
                                "binds a name or '_' today. Hint: bind the payload first, "
                                "then `pick` it inside the branch body.");
                        }
                    } while (match(TokenKind::Comma));
                }
                consume(TokenKind::RParen, "Expected ')' after pattern bindings");
            }
        }

        branch.body = parseBlock();
        stmt->branches.push_back(std::move(branch));
    }
    consume(TokenKind::RBrace, "Expected '}' to end pick block");
    return stmt;
}

std::unique_ptr<PickPattern> Parser::parsePickPattern() {
    DepthGuard guard(*this);
    if (match(TokenKind::LParen)) {
        const Token open = previous();
        auto pattern = std::make_unique<PickPattern>();
        pattern->span = spanFromToken(open);
        pattern->kind = PickPatternKind::Tuple;
        if (check(TokenKind::RParen)) {
            failAtCurrent("A tuple pattern must contain at least one element.");
        }

        bool sawComma = false;
        do {
            pattern->elements.push_back(parsePickPattern());
            if (!match(TokenKind::Comma)) {
                break;
            }
            sawComma = true;
        } while (!check(TokenKind::RParen) && !isAtEnd());

        consume(TokenKind::RParen, "Expected ')' after tuple pattern");
        if (pattern->elements.size() == 1 && !sawComma) {
            failAt(open, "A one-element tuple pattern must use a trailing comma, for example `(value,)`.");
        }
        return pattern;
    }

    if (!matchNameOrKeyword()) {
        failAtCurrent("Expected a binding, '_' or nested tuple pattern.");
    }
    const Token token = previous();
    if (check(TokenKind::LParen)) {
        failAtCurrent(
            "Nested choice patterns are not supported yet: a tuple pattern element binds a "
            "name, '_', or a nested tuple today. Hint: bind the element first, "
            "then `pick` it inside the branch body.");
    }
    auto pattern = std::make_unique<PickPattern>();
    pattern->span = spanFromToken(token);
    pattern->kind = token.text == "_" ? PickPatternKind::Wildcard : PickPatternKind::Binding;
    pattern->name = token.text;
    return pattern;
}

} // namespace claw::frontend
