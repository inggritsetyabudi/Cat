#include "claw_frontend/parser/parser_internal.h"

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
        match(TokenKind::SlashEqual) || match(TokenKind::PercentEqual) ||
        match(TokenKind::AmpEqual) || match(TokenKind::PipeEqual) ||
        match(TokenKind::CaretEqual) || match(TokenKind::ShiftLeftEqual) ||
        match(TokenKind::ShiftRightEqual)) {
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

        auto tuplePattern = parsePickPattern(false);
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
    const SourceSpan bindingNameSpan = spanFromToken(previous());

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
            stmt->nameSpan = bindingNameSpan;
            stmt->type = std::move(bindingType);
            stmt->expr = parseExpression();

            if (match(TokenKind::KwElse)) {
                consumeNameToken("Expected failure binding name after 'else'");
                stmt->failName = previous().text;
                stmt->failNameSpan = spanFromToken(previous());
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
        binding->nameSpan = bindingNameSpan;
        binding->type = std::move(bindingType);
        binding->value = parseExpression();
        return binding;
    }

    auto binding = std::make_unique<BindingStmt>();
    binding->span = bindingSpan;
    binding->isMutable = isMutable;
    binding->name = bindingName;
    binding->nameSpan = bindingNameSpan;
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
    stmt->itemSpan = spanFromToken(previous());
    if (match(TokenKind::Comma)) {
        consumeNameToken("Expected scan index variable name after ','");
        stmt->indexName = previous().text;
        stmt->indexSpan = spanFromToken(previous());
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
    stmt->nameSpan = spanFromToken(previous());
    stmt->body = parseBlock();
    return stmt;
}

std::unique_ptr<PickStmt> Parser::parsePick() {
    auto stmt = std::make_unique<PickStmt>();
    stmt->span = spanFromToken(previous());
    stmt->value = parseBlockHeaderExpression();

    consume(TokenKind::LBrace, "Expected '{' to start pick block");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        stmt->branches.push_back(parsePickBranch());
    }
    consume(TokenKind::RBrace, "Expected '}' to end pick block");
    return stmt;
}

PickBranch Parser::parsePickBranch() {
    PickBranch branch;
    if (check(TokenKind::IntLiteral) || check(TokenKind::FloatLiteral) ||
        check(TokenKind::StringLiteral) || check(TokenKind::CharLiteral)) {
        failAtCurrent(
            "Literal patterns are not supported yet: a `pick` branch is a variant tag, "
            "'_', a binding name, or a tuple pattern today. Hint: bind the value first and "
            "compare it with `if` inside the branch body.");
    }
    branch.pattern = parsePickPattern();
    branch.span = branch.pattern->span;
    if (branch.pattern->kind == PickPatternKind::Tuple) {
        branch.tuplePattern = branch.pattern.get();
    } else if (branch.pattern->kind == PickPatternKind::Wildcard) {
        branch.tag = "_";
    } else {
        // Variant tag or bare name; semantic analysis decides from the
        // picked type whether a bare name is a variant or a binding.
        branch.tag = branch.pattern->name;
    }
    collectPickPatternBindings(branch.pattern.get(), branch.bindings);

    // The PRD pattern grammar has no guards and no or-patterns; name
    // them instead of failing with a generic token error.
    if (check(TokenKind::KwIf)) {
        failAtCurrent(
            "Pick guards are not part of Cat: a branch is a pattern followed "
            "directly by its block. Hint: put the condition in an `if` inside "
            "the branch body, or split the case into more specific patterns.");
    }
    if (check(TokenKind::KwOr) || check(TokenKind::Pipe)) {
        failAtCurrent(
            "Or-patterns are not part of Cat: each `pick` branch takes one "
            "pattern. Hint: write one branch per pattern, or use the '_' "
            "catch-all branch for the remaining values.");
    }
    if (check(TokenKind::Equal) && checkAhead(1, TokenKind::Greater)) {
        // `case => ...` is one root mistake; recovering here
        // only cascades into the enclosing block's braces, so
        // report the single tutored error and stop.
        fatalError = true;
        failAtCurrent("Expected '{' to start pick branch block");
    }

    branch.body = parseBlock();
    return branch;
}

std::unique_ptr<PickPattern> Parser::parsePickPattern(bool allowVariant) {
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
            pattern->elements.push_back(parsePickPattern(allowVariant));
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

    if (check(TokenKind::IntLiteral) || check(TokenKind::FloatLiteral) ||
        check(TokenKind::StringLiteral) || check(TokenKind::CharLiteral)) {
        failAtCurrent(
            "Literal patterns are not supported yet: a pattern is a variant tag, "
            "'_', a binding name, or a tuple pattern today. Hint: bind the value "
            "first and compare it with `if` inside the branch body.");
    }
    if (!matchNameOrKeyword()) {
        failAtCurrent("Expected a variant tag, binding, '_' or tuple pattern.");
    }
    const Token token = previous();
    auto pattern = std::make_unique<PickPattern>();
    pattern->span = spanFromToken(token);
    pattern->name = token.text;
    if (token.text == "_") {
        pattern->kind = PickPatternKind::Wildcard;
        return pattern;
    }
    if (match(TokenKind::LParen)) {
        if (!allowVariant) {
            failAt(token,
                   "Variant patterns are only supported in `pick` branches: tuple "
                   "destructuring binds names, '_' or nested tuples today. Hint: "
                   "bind the value first, then `pick` it.");
        }
        pattern->kind = PickPatternKind::Variant;
        if (!check(TokenKind::RParen)) {
            do {
                // Payload patterns are positional only, matching
                // the declaration form: `circle(radius)`, never
                // `circle(radius: value)`.
                if (check(TokenKind::Identifier) &&
                    checkAhead(1, TokenKind::Colon)) {
                    const Token payloadName = peek();
                    failAt(payloadName,
                           "Choice payload patterns are positional and have no "
                           "names: bind the payload directly, for example `" +
                               pattern->name + "(value)`, not `" + pattern->name +
                               "(" + payloadName.text +
                               ": value)`. Hint: when a payload needs named "
                               "fields, wrap it in a shape in the choice "
                               "declaration and pick the shape's fields.");
                }
                pattern->elements.push_back(parsePickPattern(allowVariant));
            } while (match(TokenKind::Comma));
        }
        consume(TokenKind::RParen, "Expected ')' after variant pattern payloads");
        return pattern;
    }
    // Bare name: a binding, or a payload-free variant tag when the
    // expected type is a choice declaring it. Semantic analysis
    // resolves it from the type (PRD section 4).
    pattern->kind = PickPatternKind::Binding;
    return pattern;
}

} // namespace claw::frontend
