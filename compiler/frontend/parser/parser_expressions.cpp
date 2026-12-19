#include "frontend/parser/parser_internal.h"

#include <utility>

namespace claw::frontend {

using namespace parser_detail;

namespace {

// Arena final constructor spelling `Arena[T].new()` / `Pool[T, N].new()`
// / `Id[T].new(...)`
// carries a type argument in expression position. There is no type
// expression node in the AST, so the parsed TypeNode is encoded with
// existing expression nodes and semantic analysis decodes it:
//   Name            -> IdentExpr(Name)
//   Name[p]         -> IndexExpr(IdentExpr(Name), encode(p))
//   Name[p, q]      -> IndexExpr(IdentExpr(Name), TupleExpr(p, q))
//   (p, q)          -> TupleExpr(encode(p), encode(q))
//   ref T / ref mut T -> BorrowExpr(target = encode(T))
//   integer const   -> IntExpr (the Array[T, N] length)
// Wrong arity at the Arena/Id head is a marker CallExpr named
// __arena_type_args holding the encoded arguments.
// The encoding is only produced directly after the reserved names
// Arena/Id, so no user expression can be mistaken for it.
std::unique_ptr<Expr> encodeTypeAsExpr(const TypeNode& type) {
    std::unique_ptr<Expr> encoded;
    if (type.isIntegerConst) {
        auto literal = std::make_unique<IntExpr>();
        literal->span = type.span;
        literal->value = type.integerConstValue;
        encoded = std::move(literal);
    } else if (type.isTuple) {
        auto tuple = std::make_unique<TupleExpr>();
        tuple->span = type.span;
        for (const auto& param : type.params) {
            tuple->elements.push_back(encodeTypeAsExpr(*param));
        }
        encoded = std::move(tuple);
    } else {
        auto ident = std::make_unique<IdentExpr>();
        ident->span = type.span;
        ident->name = type.name;
        encoded = std::move(ident);
        if (!type.params.empty()) {
            auto index = std::make_unique<IndexExpr>();
            index->span = type.span;
            index->object = std::move(encoded);
            if (type.params.size() == 1) {
                index->index = encodeTypeAsExpr(*type.params.front());
            } else {
                auto tuple = std::make_unique<TupleExpr>();
                tuple->span = type.span;
                for (const auto& param : type.params) {
                    tuple->elements.push_back(encodeTypeAsExpr(*param));
                }
                index->index = std::move(tuple);
            }
            encoded = std::move(index);
        }
    }
    if (!type.viewKind.empty()) {
        auto borrow = std::make_unique<BorrowExpr>();
        borrow->span = type.span;
        borrow->isMutable = type.viewKind == "edit";
        borrow->scopeName = type.viewScope;
        borrow->target = std::move(encoded);
        encoded = std::move(borrow);
    }
    return encoded;
}

} // namespace

std::unique_ptr<Expr> Parser::parseBlockHeaderExpression() {
    SuppressShapeLiteralGuard guard(*this);
    return parseExpression();
}

std::unique_ptr<IfExpr> Parser::parseIfExpression() {
    auto expr = std::make_unique<IfExpr>();
    expr->span = spanFromToken(previous());
    expr->condition = parseBlockHeaderExpression();
    expr->thenBlock = parseBlock();

    if (match(TokenKind::KwElse)) {
        if (match(TokenKind::KwIf)) {
            auto nested = parseIfExpression();
            auto block = std::make_unique<BlockStmt>();
            block->span = nested->span;
            auto tail = std::make_unique<ExprStmt>();
            tail->span = nested->span;
            tail->expr = std::move(nested);
            block->statements.push_back(std::move(tail));
            expr->elseBlock = std::move(block);
        } else {
            expr->elseBlock = parseBlock();
        }
    }

    return expr;
}

std::unique_ptr<PickExpr> Parser::parsePickExpression() {
    auto expr = std::make_unique<PickExpr>();
    expr->span = spanFromToken(previous());
    expr->value = parseBlockHeaderExpression();

    consume(TokenKind::LBrace, "Expected '{' to start pick block");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        expr->branches.push_back(parsePickBranch());
    }
    consume(TokenKind::RBrace, "Expected '}' to end pick block");
    return expr;
}

std::unique_ptr<Expr> Parser::parseExpression(int minBindingPower) {
    DepthGuard guard(*this);
    auto left = parseUnary();
    bool sawComparison = false;
    bool sawRange = false;

    const auto bindingPower = [](TokenKind kind) -> int {
        switch (kind) {
        case TokenKind::KwOr: return 10;
        case TokenKind::KwAnd: return 20;
        case TokenKind::EqEq:
        case TokenKind::NotEq:
        case TokenKind::Less:
        case TokenKind::LessEq:
        case TokenKind::Greater:
        case TokenKind::GreaterEq:
        case TokenKind::KwIn:
        case TokenKind::KwIs: return 30;
        // Bitwise binds tighter than comparison (PRD section 6, and
        // Setya 2026-12-19): `a & b == c` is `(a & b) == c`, unlike
        // C. Order high to low: << >>, &, ^, |, comparison.
        case TokenKind::Pipe: return 32;
        case TokenKind::Caret: return 34;
        case TokenKind::Amp: return 36;
        case TokenKind::ShiftLeft:
        case TokenKind::ShiftRight: return 38;
        case TokenKind::Plus:
        case TokenKind::Minus: return 40;
        case TokenKind::Star:
        case TokenKind::Slash:
        case TokenKind::Percent: return 50;
        case TokenKind::KwAs: return 55;
        case TokenKind::DotDot:
        case TokenKind::DotDotEqual: return 5;
        default: return -1;
    }
    };
    const auto isComparison = [](TokenKind kind) {
        return kind == TokenKind::EqEq || kind == TokenKind::NotEq ||
            kind == TokenKind::Less || kind == TokenKind::LessEq ||
            kind == TokenKind::Greater || kind == TokenKind::GreaterEq ||
            kind == TokenKind::KwIn || kind == TokenKind::KwIs;
    };
    const auto isRange = [](TokenKind kind) {
        return kind == TokenKind::DotDot || kind == TokenKind::DotDotEqual;
    };

    int chainLength = 0;
    while (true) {
        // Left-deep chains build deep ASTs iteratively; bound them so
        // later recursive passes and AST teardown stay stack-safe.
        if (++chainLength > 512) {
            fatalError = true;
            failAtCurrent("Expression chain is too long (limit 512 operators); split it with intermediate bindings.");
        }
        const TokenKind kind = peek().kind;
        const int leftBindingPower = bindingPower(kind);
        if (leftBindingPower < minBindingPower) {
            break;
        }
        if (isComparison(kind) && sawComparison) {
            failAtCurrent("Comparison operators are non-associative; combine comparisons with `and`.");
        }
        if (isRange(kind) && sawRange) {
            failAtCurrent("Range operators `..` and `..=` are non-associative; add parentheses.");
        }

        const Token opToken = advance();
        if (kind == TokenKind::KwIs) {
            // `value is variant` tests a choice variant and yields
            // Bool (Setya, 2026-12-19). The right side is a bare
            // variant tag: a payload binding form is rejected here
            // by name, and semantic analysis checks that the left
            // side is a choice declaring the variant.
            if (!check(TokenKind::Identifier)) {
                failAtCurrent(
                    "Expected a choice variant name after `is`, for example "
                    "`shape is circle`. Hint: `is` only tests which variant a "
                    "choice value holds; use `pick` to bind payload values.");
            }
            advance();
            const Token variantToken = previous();
            if (check(TokenKind::LParen)) {
                failAt(variantToken,
                       "`is` does not bind payload values: write `value is " +
                           variantToken.text + "` to test the variant, and use "
                           "`pick` with a `" + variantToken.text +
                           "(...)` branch to bind the payload.");
            }
            auto expr = std::make_unique<BinaryExpr>();
            expr->span = left->span;
            expr->op = "is";
            expr->left = std::move(left);
            auto variant = std::make_unique<IdentExpr>();
            variant->span = spanFromToken(variantToken);
            variant->name = variantToken.text;
            expr->right = std::move(variant);
            left = std::move(expr);
            sawComparison = true;
            continue;
        }
        if (kind == TokenKind::KwAs) {
            auto cast = std::make_unique<UnaryExpr>();
            cast->span = left->span;
            auto target = parseType();
            cast->op = "as:" + target->name;
            cast->operand = std::move(left);
            left = std::move(cast);
            continue;
        }
        auto expr = std::make_unique<BinaryExpr>();
        expr->span = left->span;
        expr->op = opToken.text;
        expr->left = std::move(left);
        if (kind == TokenKind::KwIn) {
            expr->right = parseExpression(leftBindingPower + 1);
            if (check(TokenKind::DotDot) || check(TokenKind::DotDotEqual)) {
                if (sawRange) {
                    failAtCurrent("Range operators `..` and `..=` are non-associative; add parentheses.");
                }
                const Token rangeToken = advance();
                auto rangeExpr = std::make_unique<BinaryExpr>();
                rangeExpr->span = expr->right->span;
                rangeExpr->op = rangeToken.text;
                rangeExpr->left = std::move(expr->right);
                rangeExpr->right = parseExpression(leftBindingPower + 1);
                expr->right = std::move(rangeExpr);
                sawRange = true;
            }
        } else {
            expr->right = parseExpression(leftBindingPower + 1);
        }
        left = std::move(expr);
        sawComparison = sawComparison || isComparison(kind);
        sawRange = sawRange || isRange(kind);
    }

    return left;
}

std::unique_ptr<Expr> Parser::parseUnary() {
    DepthGuard guard(*this);
    if (match(TokenKind::KwRef)) {
        auto borrow = std::make_unique<BorrowExpr>();
        borrow->span = spanFromToken(previous());
        if (match(TokenKind::KwMut)) {
            borrow->isMutable = true;
        }
        if (match(TokenKind::LBracket)) {
            if (borrow->isMutable) {
                failAt(previous(), "`ref mut[s]` is not supported. Scoped views are written `ref[s]`.");
            }
            consumeNameToken("Expected scope name inside ref[...]");
            borrow->scopeName = previous().text;
            consume(TokenKind::RBracket, "Expected ']' after scope name");
        }
        borrow->target = parseUnary();
        return borrow;
    }

    if (match(TokenKind::Minus) || match(TokenKind::KwNot) ||
        match(TokenKind::Tilde)) {
        auto unary = std::make_unique<UnaryExpr>();
        unary->span = spanFromToken(previous());
        unary->op = previous().text;
        unary->operand = parseUnary();
        return unary;
    }

    return parsePostfix();
}

std::unique_ptr<Expr> Parser::parsePostfix() {
    auto expr = parsePrimary();
    int chainLength = 0;
    while (true) {
        if (++chainLength > 512) {
            fatalError = true;
            failAtCurrent("Postfix chain is too long (limit 512); split it with intermediate bindings.");
        }
        if (auto* ident = dynamic_cast<IdentExpr*>(expr.get())) {
            // `Arena[T].new()` / `Pool[T, N].new()` / `Id[T].new(...)`:
            // bracketed type arguments after a reserved arena name,
            // encoded for sema (see encodeTypeAsExpr). Parsing them as
            // types here keeps nested generics, tuples and Array[T, N]
            // payloads working. Pool takes a payload type plus an
            // integer capacity literal.
            if ((ident->name == "Arena" || ident->name == "Pool" ||
                 ident->name == "Id") &&
                check(TokenKind::LBracket)) {
                const SourceSpan span = ident->span;
                const std::string name = ident->name;
                const size_t expectedArity = name == "Pool" ? 2 : 1;
                auto params = parseBracketTypeArguments(name == "Pool");
                auto head = std::make_unique<IdentExpr>();
                head->span = span;
                head->name = name;
                auto index = std::make_unique<IndexExpr>();
                index->span = span;
                index->object = std::move(head);
                if (params.size() == expectedArity && params.size() == 1) {
                    index->index = encodeTypeAsExpr(*params.front());
                } else if (params.size() == expectedArity) {
                    auto tuple = std::make_unique<TupleExpr>();
                    tuple->span = span;
                    for (const auto& param : params) {
                        tuple->elements.push_back(encodeTypeAsExpr(*param));
                    }
                    index->index = std::move(tuple);
                } else {
                    // Wrong arity (Arena[] / Arena[A, B] / Pool[T]):
                    // encode as a
                    // marker call so sema can reject it by name instead
                    // of mistaking it for a tuple payload Arena[(A, B)].
                    auto marker = std::make_unique<CallExpr>();
                    marker->span = span;
                    auto markerName = std::make_unique<IdentExpr>();
                    markerName->span = span;
                    markerName->name = "__arena_type_args";
                    marker->callee = std::move(markerName);
                    for (const auto& param : params) {
                        marker->args.push_back(encodeTypeAsExpr(*param));
                    }
                    index->index = std::move(marker);
                }
                expr = std::move(index);
                continue;
            }

            const bool startsShapeLiteralBody =
                suppressShapeLiteralDepth == 0 &&
                checkAhead(0, TokenKind::LBrace) &&
                (checkAhead(1, TokenKind::RBrace) ||
                 (pos + 2 < tokens.size() && isNameToken(tokens[pos + 1].kind) && checkAhead(2, TokenKind::Colon)));

            if (suppressShapeLiteralDepth == 0 &&
                check(TokenKind::LBracket) && checkAhead(1, TokenKind::Identifier) &&
                checkAhead(2, TokenKind::RBracket) && checkAhead(3, TokenKind::LBrace) &&
                (checkAhead(4, TokenKind::RBrace) ||
                 (pos + 5 < tokens.size() && isNameToken(tokens[pos + 4].kind) && checkAhead(5, TokenKind::Colon)))) {
                consume(TokenKind::LBracket, "Expected '[' after shape name.");
                consumeNameToken("Expected named scope after '[' in shape literal.");
                const std::string scopeName = previous().text;
                consume(TokenKind::RBracket, "Expected ']' after named scope in shape literal.");
                expr = parseShapeInitExpr(ident->name, scopeName, ident->span);
                continue;
            }

            if (startsShapeLiteralBody) {
                expr = parseShapeInitExpr(ident->name, {}, ident->span);
                continue;
            }
        }

        if (match(TokenKind::LParen)) {
            auto call = std::make_unique<CallExpr>();
            call->span = expr->span;
            call->callee = std::move(expr);
            if (!check(TokenKind::RParen)) {
                AllowShapeLiteralGuard allow(*this);
                do {
                    // Arguments are positional only; a name followed
                    // by ':' is the named form (including a named
                    // choice payload at construction). Name it
                    // instead of failing on the ':' generically.
                    if (check(TokenKind::Identifier) &&
                        checkAhead(1, TokenKind::Colon)) {
                        const Token argName = peek();
                        failAt(argName,
                               "Named arguments are not part of Cat: arguments "
                               "are positional, so write the value only, not `" +
                                   argName.text +
                                   ": value`. Hint: choice payloads are "
                                   "positional too; when a payload needs named "
                                   "fields, wrap it in a shape and pass the shape.");
                    }
                    call->args.push_back(parseExpression());
                } while (match(TokenKind::Comma));
            }
            consume(TokenKind::RParen, "Expected ')' after arguments");
            expr = std::move(call);
            continue;
        }

        if (match(TokenKind::Dot)) {
            auto member = std::make_unique<MemberExpr>();
            member->span = expr->span;
            member->object = std::move(expr);
            if (match(TokenKind::IntLiteral)) {
                member->member = previous().text;
            } else {
                consumeNameToken("Expected member name or numeric tuple projection after '.'");
                member->member = previous().text;
            }
            expr = std::move(member);
            continue;
        }

        if (match(TokenKind::LBracket)) {
            auto index = std::make_unique<IndexExpr>();
            index->span = expr->span;
            index->object = std::move(expr);
            {
                AllowShapeLiteralGuard allow(*this);
                index->index = parseExpression();
            }
            consume(TokenKind::RBracket, "Expected ']' after index expression");
            expr = std::move(index);
            continue;
        }

        break;
    }
    return expr;
}

std::unique_ptr<ShapeInitExpr> Parser::parseShapeInitExpr(std::string name, std::string scopeName, SourceSpan span) {
    auto expr = std::make_unique<ShapeInitExpr>();
    expr->span = span;
    expr->name = std::move(name);
    expr->scopeName = std::move(scopeName);

    consume(TokenKind::LBrace, "Expected '{' to start shape literal.");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        ShapeInitField field;
        consumeNameToken("Expected field name in shape literal.");
        field.span = spanFromToken(previous());
        field.name = previous().text;
        consume(TokenKind::Colon, "Expected ':' after shape literal field name.");
        {
            AllowShapeLiteralGuard allow(*this);
            field.value = parseExpression();
        }
        expr->fields.push_back(std::move(field));
        match(TokenKind::Comma);
    }
    consume(TokenKind::RBrace, "Expected '}' to end shape literal.");
    return expr;
}

std::unique_ptr<Expr> Parser::parsePrimary() {
    if (check(TokenKind::CharError)) {
        failAtCurrent(peek().text);
    }
    if (check(TokenKind::StringError)) {
        failAtCurrent(peek().text);
    }
    if (check(TokenKind::Error)) {
        failAtCurrent("Unexpected token in source.");
    }

    if (match(TokenKind::KwIf)) {
        return parseIfExpression();
    }
    if (match(TokenKind::KwPick)) {
        return parsePickExpression();
    }

    if (match(TokenKind::KwTrue)) {
        auto expr = std::make_unique<BoolExpr>();
        expr->span = spanFromToken(previous());
        expr->value = true;
        return expr;
    }
    if (match(TokenKind::KwFalse)) {
        auto expr = std::make_unique<BoolExpr>();
        expr->span = spanFromToken(previous());
        expr->value = false;
        return expr;
    }
    if (match(TokenKind::IntLiteral)) {
        auto expr = std::make_unique<IntExpr>();
        expr->span = spanFromToken(previous());
        expr->value = previous().text;
        return expr;
    }
    if (match(TokenKind::FloatLiteral)) {
        auto expr = std::make_unique<FloatExpr>();
        expr->span = spanFromToken(previous());
        expr->value = previous().text;
        return expr;
    }
    if (match(TokenKind::Identifier) || match(TokenKind::KwSelf) || match(TokenKind::KwView)) {
        const Token identToken = previous();
        // PRD section 2: vec[/set(/map{ are reserved collection
        // literals. `vec[...]` is implemented for plain scalar
        // elements; set/map stay staged, named here instead of being
        // misread as a call or a shape literal.
        if (identToken.text == "vec" && check(TokenKind::LBracket)) {
            advance();
            auto vec = std::make_unique<ArrayExpr>();
            vec->span = spanFromToken(identToken);
            vec->isVec = true;
            if (!check(TokenKind::RBracket)) {
                AllowShapeLiteralGuard allow(*this);
                do {
                    vec->elements.push_back(parseExpression());
                } while (match(TokenKind::Comma) && !check(TokenKind::RBracket));
            }
            consume(TokenKind::RBracket, "Expected ']' after vec literal.");
            return vec;
        }
        const bool stagedCollectionLiteral =
            (identToken.text == "set" && check(TokenKind::LParen)) ||
            (identToken.text == "map" && check(TokenKind::LBrace));
        if (stagedCollectionLiteral) {
            failAt(identToken,
                   "Collection literal `" + identToken.text +
                       (identToken.text == "set" ? "(...)`" : "{...}`") +
                       " is not supported yet: Set and Map cannot be compiled to native code yet. "
                       "Hint: use vec[...] for an owned Vec with plain scalar elements "
                       "sequence today; there is no Set or Map replacement yet.");
        }
        auto expr = std::make_unique<IdentExpr>();
        expr->span = spanFromToken(identToken);
        expr->name = identToken.text;
        return expr;
    }
    if (match(TokenKind::StringLiteral)) {
        auto expr = std::make_unique<StringExpr>();
        expr->span = spanFromToken(previous());
        expr->value = previous().text;
        return expr;
    }
    if (match(TokenKind::CharLiteral)) {
        auto expr = std::make_unique<CharExpr>();
        expr->span = spanFromToken(previous());
        expr->value = static_cast<uint32_t>(std::stoul(previous().text));
        return expr;
    }
    if (match(TokenKind::LBracket)) {
        const Token openToken = previous();
        auto array = std::make_unique<ArrayExpr>();
        array->span = spanFromToken(openToken);
        if (!check(TokenKind::RBracket)) {
            AllowShapeLiteralGuard allow(*this);
            do {
                array->elements.push_back(parseExpression());
            } while (match(TokenKind::Comma) && !check(TokenKind::RBracket));
        }
        consume(TokenKind::RBracket, "Expected ']' after array literal.");
        return array;
    }
    if (match(TokenKind::LParen)) {
        const Token openToken = previous();
        if (match(TokenKind::RParen)) {
            auto tuple = std::make_unique<TupleExpr>();
            tuple->span = spanFromToken(openToken);
            return tuple;
        }

        AllowShapeLiteralGuard allow(*this);
        auto first = parseExpression();
        if (!match(TokenKind::Comma)) {
            consume(TokenKind::RParen, "Expected ')' after grouped expression");
            return first;
        }

        auto tuple = std::make_unique<TupleExpr>();
        tuple->span = spanFromToken(openToken);
        tuple->elements.push_back(std::move(first));
        while (!check(TokenKind::RParen) && !isAtEnd()) {
            tuple->elements.push_back(parseExpression());
            if (!match(TokenKind::Comma)) {
                break;
            }
        }
        consume(TokenKind::RParen, "Expected ')' after tuple literal");
        return tuple;
    }

    failAtCurrent("Expected expression.");
}

} // namespace claw::frontend
