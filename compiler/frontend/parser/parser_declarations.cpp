#include "frontend/parser/parser_internal.h"

#include <utility>

namespace claw::frontend {

using namespace parser_detail;

ImportItem Parser::parseImportItem() {
    ImportItem item;
    consumeNameToken("Expected import item name");
    item.name = previous().text;
    if (match(TokenKind::KwAs)) {
        consumeNameToken("Expected import alias after 'as'");
        item.alias = previous().text;
    }
    return item;
}

ImportDecl Parser::parseImportDeclaration() {
    ImportDecl imp;
    imp.span = spanFromToken(previous());

    if (match(TokenKind::KwSuper)) {
        imp.isSuper = true;
        imp.modulePath = "super";
        consume(TokenKind::Dot, "Expected '.' after 'super'");
        consume(TokenKind::LBrace, "Expected '{' for import items");
        if (!check(TokenKind::RBrace)) {
            do {
                imp.items.push_back(parseImportItem());
            } while (match(TokenKind::Comma));
        }
        consume(TokenKind::RBrace, "Expected '}' after import items");
        return imp;
    }

    consumeNameToken("Expected module name");
    imp.modulePath = previous().text;
    while (match(TokenKind::Dot)) {
        if (check(TokenKind::LBrace)) {
            consume(TokenKind::LBrace, "Expected '{' for import items");
            if (!check(TokenKind::RBrace)) {
                do {
                    imp.items.push_back(parseImportItem());
                } while (match(TokenKind::Comma));
            }
            consume(TokenKind::RBrace, "Expected '}' after import items");
            return imp;
        }

        consumeNameToken("Expected module path segment");
        imp.modulePath += "." + previous().text;
    }

    if (match(TokenKind::KwAs)) {
        consumeNameToken("Expected module alias after 'as'");
        imp.alias = previous().text;
    }

    return imp;
}

void Parser::parseTypeParameterList(std::vector<std::string>* out) {
    if (!out) {
        return;
    }

    if (match(TokenKind::LBracket)) {
        if (!check(TokenKind::RBracket)) {
            do {
                consumeNameToken("Expected type parameter");
                out->push_back(previous().text);
            } while (match(TokenKind::Comma));
        }
        consume(TokenKind::RBracket, "Expected ']' after type parameters");
    }
}

std::vector<std::unique_ptr<TypeNode>> Parser::parseBracketTypeArguments() {
    std::vector<std::unique_ptr<TypeNode>> params;
    consume(TokenKind::LBracket, "Expected '[' to start type arguments");
    if (!check(TokenKind::RBracket)) {
        do {
            params.push_back(parseType());
        } while (match(TokenKind::Comma));
    }
    consume(TokenKind::RBracket, "Expected ']' after type arguments");
    return params;
}

std::unique_ptr<ModuleDecl> Parser::parseFile() {
    // A block comment can consume the rest of a declaration or expression.
    // Diagnose its opening delimiter before parser recovery can hide the error.
    for (const auto& token : tokens) {
        if (token.kind == TokenKind::CommentError) {
            throw DiagnosticError(
                "Lexing failed.",
                std::vector<Diagnostic>{Diagnostic{
                    "lexer", token.text, spanFromToken(token)}});
        }
    }
    auto module = std::make_unique<ModuleDecl>();
    module->span = spanFromToken(peek());
    bool hasPendingDocumentation = false;
    std::string pendingDocumentation;
    SourceSpan pendingDocumentationSpan;

    while (!isAtEnd()) {
        if (match(TokenKind::DocComment)) {
            const Token& token = previous();
            if (!hasPendingDocumentation) {
                pendingDocumentationSpan = spanFromToken(token);
                hasPendingDocumentation = true;
            } else {
                pendingDocumentation += '\n';
            }
            std::string line = token.text;
            if (!line.empty() && line.front() == ' ') {
                line.erase(line.begin());
            }
            pendingDocumentation += line;
            continue;
        }

        const size_t beforeDecl = pos;
        try {
            if (match(TokenKind::KwImport)) {
                module->imports.push_back(parseImportDeclaration());
                continue;
            }

            auto decl = parseDeclaration();
            if (decl) {
                if (hasPendingDocumentation) {
                    decl->documentation = pendingDocumentation;
                    decl->documentationSpan = pendingDocumentationSpan;
                    if (!decl->isShared) {
                        std::string name = "declaration";
                        if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
                            name = fn->name;
                        } else if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
                            name = shape->name;
                        } else if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
                            name = choice->name;
                        } else if (const auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get())) {
                            name = impl->typeName;
                        } else if (const auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
                            name = contract->name;
                        } else if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
                            name = stat->name;
                        }
                        Diagnostic warning{
                            "doc",
                            "Documentation comment on non-share declaration '" + name +
                                "' will not be included by `claw doc`.",
                            pendingDocumentationSpan};
                        warning.severity = DiagnosticSeverity::Warning;
                        module->warnings.push_back(std::move(warning));
                    }
                    pendingDocumentation.clear();
                    pendingDocumentationSpan = {};
                    hasPendingDocumentation = false;
                }
                module->declarations.push_back(std::move(decl));
            }
        } catch (const DiagnosticError& error) {
            if (fatalError) throw;
            recordDiagnostic(error);
            if (fatalError) {
                throw DiagnosticError("Parsing failed with " + std::to_string(diagnostics.size()) + " errors.", diagnostics);
            }
            synchronizeTopLevel();
            if (pos == beforeDecl && !isAtEnd()) {
                advance();
            }
        }
    }

    if (hasPendingDocumentation) {
        Diagnostic warning{
            "doc",
            "Documentation comment has no following top-level declaration.",
            pendingDocumentationSpan};
        warning.severity = DiagnosticSeverity::Warning;
        module->warnings.push_back(std::move(warning));
    }

    if (!diagnostics.empty()) {
        throw DiagnosticError(
            "Parsing failed with " + std::to_string(diagnostics.size()) + " errors.",
            diagnostics);
    }

    return module;
}

std::unique_ptr<Decl> Parser::parseDeclaration() {
    bool isShared = match(TokenKind::KwShare);
    const bool isViewShape = (check(TokenKind::KwView) || (check(TokenKind::Identifier) && peek().text == "view")) &&
                             checkAhead(1, TokenKind::KwShape);
    if (isViewShape) {
        advance();
    }

    if (match(TokenKind::KwFn)) {
        if (isViewShape) {
            failAt(previous(), "'view' may only be used with 'shape'.");
        }
        auto fn = parseFnDeclaration();
        fn->isShared = isShared;
        return fn;
    }
    if (match(TokenKind::KwShape)) {
        auto shape = parseShapeDeclaration(isViewShape);
        shape->isShared = isShared;
        return shape;
    }
    if (match(TokenKind::KwChoice)) {
        if (isViewShape) {
            failAt(previous(), "'view' may only be used with 'shape'.");
        }
        auto choice = parseChoiceDeclaration();
        choice->isShared = isShared;
        return choice;
    }
    if (isViewShape) {
        failAt(previous(), "Expected 'shape' after 'view'.");
    }
    if (match(TokenKind::KwImplements)) {
        return parseImplementsDeclaration();
    }
    if (match(TokenKind::KwContract)) {
        return parseContractDeclaration();
    }
    if (match(TokenKind::KwStatic)) {
        if (isShared) {
            failAt(previous(), "`static` cannot be combined with `share`.");
        }
        auto stat = std::make_unique<StaticDecl>();
        stat->span = spanFromToken(previous());
        consumeNameToken("Expected static name");
        stat->name = previous().text;
        consume(TokenKind::Colon, "Expected ':' after static name");
        stat->type = parseType();
        consume(TokenKind::Equal, "Expected '=' for static initializer");
        stat->init = parseExpression();
        return stat;
    }
    failAtCurrent("Unexpected token at top level.");
}

std::unique_ptr<FnDecl> Parser::parseFnDeclaration() {
    auto fn = std::make_unique<FnDecl>();
    fn->span = spanFromToken(previous());

    consumeNameToken("Expected function name");
    fn->name = previous().text;

    consume(TokenKind::LParen, "Expected '(' for parameters");
    if (!check(TokenKind::RParen)) {
        do {
            FnParam param;
            if (match(TokenKind::KwSelf)) {
                param.span = spanFromToken(previous());
                param.name = "self";
                param.isSelf = true;
                if (match(TokenKind::Colon)) {
                    if (match(TokenKind::KwRef)) {
                        auto selfType = std::make_unique<TypeNode>();
                        selfType->span = spanFromToken(previous());
                        selfType->viewKind = match(TokenKind::KwMut) ? "edit" : "look";
                        selfType->name = "Self";
                        param.type = std::move(selfType);
                    } else {
                        param.type = parseType();
                    }
                } else {
                    auto selfType = std::make_unique<TypeNode>();
                    selfType->span = param.span;
                    selfType->name = "Self";
                    param.type = std::move(selfType);
                }
            } else {
                consumeNameToken("Expected parameter name");
                param.span = spanFromToken(previous());
                param.name = previous().text;
                consume(TokenKind::Colon, "Expected ':' after param name");
                param.type = parseType();
            }
            fn->params.push_back(std::move(param));
        } while (match(TokenKind::Comma));
    }
    consume(TokenKind::RParen, "Expected ')' after parameters");

    if (match(TokenKind::Arrow)) {
        fn->returnType = parseType();
    }

    if (check(TokenKind::LBrace)) {
        fn->body = parseBlock();
    }
    return fn;
}

std::unique_ptr<ShapeDecl> Parser::parseShapeDeclaration(bool isViewShape) {
    auto shape = std::make_unique<ShapeDecl>();
    shape->span = spanFromToken(previous());
    shape->isViewShape = isViewShape;

    consumeNameToken("Expected shape name");
    shape->name = previous().text;
    if (isViewShape) {
        consume(TokenKind::LBracket, "Expected '[' after view shape name.");
        consumeNameToken("Expected named scope parameter for view shape.");
        shape->scopeParamName = previous().text;
        consume(TokenKind::RBracket, "Expected ']' after view shape scope parameter.");
    } else {
        parseTypeParameterList(&shape->typeParams);
    }

    consume(TokenKind::LBrace, "Expected '{' to start shape body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        ShapeField field;
        field.isShared = match(TokenKind::KwShare);
        consumeNameToken("Expected field name");
        field.span = spanFromToken(previous());
        field.name = previous().text;
        consume(TokenKind::Colon, "Expected ':' after field name");
        field.type = parseType();
        shape->fields.push_back(std::move(field));
        match(TokenKind::Comma);
    }
    consume(TokenKind::RBrace, "Expected '}' to end shape body");
    return shape;
}

std::unique_ptr<ImplementsDecl> Parser::parseImplementsDeclaration() {
    auto impl = std::make_unique<ImplementsDecl>();
    impl->span = spanFromToken(previous());

    consumeNameToken("Expected shape name after 'implements'");
    impl->typeName = previous().text;
    parseTypeParameterList(&impl->typeParams);

    if (match(TokenKind::KwWith)) {
        consumeNameToken("Expected contract name after 'with'");
        impl->contractName = previous().text;
    }

    consume(TokenKind::LBrace, "Expected '{' to start implements body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        if (!match(TokenKind::KwFn)) {
            failAtCurrent("Expected 'fn' inside 'implements' block");
        }
        auto fn = parseFnDeclaration();
        impl->methods.push_back(std::move(fn));
    }
    consume(TokenKind::RBrace, "Expected '}' to end implements body");
    return impl;
}

std::unique_ptr<ContractDecl> Parser::parseContractDeclaration() {
    auto contract = std::make_unique<ContractDecl>();
    contract->span = spanFromToken(previous());

    consumeNameToken("Expected contract name");
    contract->name = previous().text;
    parseTypeParameterList(&contract->typeParams);

    consume(TokenKind::LBrace, "Expected '{' to start contract body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        if (!match(TokenKind::KwFn)) {
            failAtCurrent("Expected 'fn' inside 'contract' block");
        }
        auto fn = parseFnDeclaration();
        // In contracts, methods usually have no body. 
        // parseFnDeclaration() parses an optional block if '{' is present, otherwise expects no block.
        // If there's no block, fn->body will be null, which is correct for contract interfaces.
        contract->methods.push_back(std::move(fn));
    }
    consume(TokenKind::RBrace, "Expected '}' to end contract body");
    return contract;
}

std::unique_ptr<ChoiceDecl> Parser::parseChoiceDeclaration() {
    auto choice = std::make_unique<ChoiceDecl>();
    choice->span = spanFromToken(previous());

    consumeNameToken("Expected choice name");
    choice->name = previous().text;
    parseTypeParameterList(&choice->typeParams);

    consume(TokenKind::LBrace, "Expected '{' to start choice body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        ChoiceVariant variant;
        if (!matchNameOrKeyword()) {
            failAtCurrent("Expected variant tag");
        }
        variant.span = spanFromToken(previous());
        variant.tag = previous().text;

        if (match(TokenKind::LParen)) {
            if (!check(TokenKind::RParen)) {
                do {
                    FnParam payload;
                    consumeNameToken("Expected payload name");
                    payload.span = spanFromToken(previous());
                    payload.name = previous().text;
                    consume(TokenKind::Colon, "Expected ':' after payload name");
                    payload.type = parseType();
                    variant.payloads.push_back(std::move(payload));
                } while (match(TokenKind::Comma));
            }
            consume(TokenKind::RParen, "Expected ')' after payloads");
        }

        choice->variants.push_back(std::move(variant));
    }
    consume(TokenKind::RBrace, "Expected '}' to end choice body");
    return choice;
}

std::unique_ptr<TypeNode> Parser::parseType() {
    DepthGuard guard(*this);
    auto type = std::make_unique<TypeNode>();
    const Token startToken = peek();
    type->span = spanFromToken(startToken);

    if (match(TokenKind::KwRef)) {
        if (match(TokenKind::KwMut)) {
            type->viewKind = "edit";
        } else {
            type->viewKind = "look";
        }
        if (match(TokenKind::LBracket)) {
            if (type->viewKind == "edit") {
                failAt(previous(), "`ref mut[s]` is not supported. Scope-bound borrows currently use `ref[s]`.");
            }
            consumeNameToken("Expected scope name inside ref[]");
            type->viewScope = previous().text;
            consume(TokenKind::RBracket, "Expected ']' after scope name");
        }
    }

    if (match(TokenKind::LParen)) {
        if (match(TokenKind::RParen)) {
            type->name = "Unit";
            return type;
        }

        auto first = parseType();
        if (!match(TokenKind::Comma)) {
            consume(TokenKind::RParen, "Expected ')' after grouped type");
            if (!type->viewKind.empty()) {
                first->viewKind = type->viewKind;
                first->viewScope = type->viewScope;
            }
            return first;
        }

        type->name = "Tuple";
        type->isTuple = true;
        type->params.push_back(std::move(first));
        while (!check(TokenKind::RParen) && !isAtEnd()) {
            type->params.push_back(parseType());
            if (!match(TokenKind::Comma)) {
                break;
            }
        }
        consume(TokenKind::RParen, "Expected ')' after tuple type");
        return type;
    }

    consumeNameToken("Expected type name");
    type->name = previous().text;

    if (check(TokenKind::LBracket)) {
        if (type->name == "Array") {
            consume(TokenKind::LBracket, "Expected '[' after Array");
            type->params.push_back(parseType());
            consume(TokenKind::Comma, "Array type requires an element type and a fixed length literal.");
            if (!match(TokenKind::IntLiteral)) {
                failAtCurrent("Array length must be a positive integer literal.");
            }
            auto length = std::make_unique<TypeNode>();
            length->span = spanFromToken(previous());
            length->name = previous().text;
            length->isIntegerConst = true;
            length->integerConstValue = previous().text;
            type->params.push_back(std::move(length));
            consume(TokenKind::RBracket, "Expected ']' after Array length.");
        } else {
            type->params = parseBracketTypeArguments();
        }
    }

    return type;
}

} // namespace claw::frontend
