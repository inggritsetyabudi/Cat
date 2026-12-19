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

std::vector<std::unique_ptr<TypeNode>> Parser::parseBracketTypeArguments(bool allowIntegerConst) {
    std::vector<std::unique_ptr<TypeNode>> params;
    consume(TokenKind::LBracket, "Expected '[' to start type arguments");
    if (!check(TokenKind::RBracket)) {
        do {
            if (allowIntegerConst && match(TokenKind::IntLiteral)) {
                auto capacity = std::make_unique<TypeNode>();
                capacity->span = spanFromToken(previous());
                capacity->name = previous().text;
                capacity->isIntegerConst = true;
                capacity->integerConstValue = previous().text;
                params.push_back(std::move(capacity));
            } else {
                params.push_back(parseType());
            }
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
                for (auto& pending : pendingDecls) {
                    module->declarations.push_back(std::move(pending));
                }
                pendingDecls.clear();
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


namespace {

// The closed v1 builtin annotation list (PRD section 15). Adding a
// name here is a language decision, not a parser convenience:
// `@derive`/`@inline` from design examples stay unknown until the
// macro/annotation design that owns them is ratified.
bool isBuiltinAnnotation(const std::string& name) {
    return name == "constructor" || name == "test" || name == "deprecated";
}

std::unique_ptr<TypeNode> cloneTypeNode(const TypeNode& type) {
    auto copy = std::make_unique<TypeNode>();
    copy->span = type.span;
    copy->name = type.name;
    copy->isIntegerConst = type.isIntegerConst;
    copy->integerConstValue = type.integerConstValue;
    copy->isTuple = type.isTuple;
    copy->viewKind = type.viewKind;
    copy->scopeName = type.scopeName;
    copy->viewScope = type.viewScope;
    for (const auto& param : type.params) {
        copy->params.push_back(cloneTypeNode(*param));
    }
    return copy;
}

} // namespace

std::vector<Annotation> Parser::parseAnnotations() {
    std::vector<Annotation> annotations;
    while (match(TokenKind::At)) {
        const Token atToken = previous();
        if (!check(TokenKind::Identifier)) {
            failAtCurrent(
                "Expected an annotation name after '@', for example "
                "`@constructor`, `@test`, or `@deprecated`.");
        }
        advance();
        const Token nameToken = previous();
        Annotation annotation;
        annotation.span = spanFromToken(atToken);
        annotation.span.length = 1 + nameToken.text.size();
        annotation.name = nameToken.text;
        if (!isBuiltinAnnotation(annotation.name)) {
            failAt(atToken,
                   "Unknown annotation '@" + annotation.name +
                       "'. Cat has only the compiler-builtin annotations "
                       "`@constructor`, `@test`, and `@deprecated`; an unknown "
                       "annotation is an error, never ignored. Hint: check the "
                       "spelling, or remove the annotation.");
        }
        if (check(TokenKind::LParen)) {
            failAt(nameToken,
                   "Annotation '@" + annotation.name +
                       "' takes no arguments. Hint: write it without "
                       "parentheses, for example `@" + annotation.name + "`.");
        }
        for (const auto& existing : annotations) {
            if (existing.name == annotation.name) {
                failAt(atToken,
                       "Duplicate annotation '@" + annotation.name +
                           "'. Hint: keep one `@" + annotation.name + "`.");
            }
        }
        annotations.push_back(std::move(annotation));
    }
    return annotations;
}

void Parser::validateAnnotations(
    const std::vector<Annotation>& annotations, const std::string& targetKind) {
    for (const auto& annotation : annotations) {
        const bool allowed =
            (annotation.name == "constructor" && targetKind == "shape") ||
            (annotation.name == "test" && targetKind == "fn") ||
            (annotation.name == "deprecated" &&
             (targetKind == "fn" || targetKind == "method"));
        if (allowed) {
            continue;
        }
        const std::string remedy =
            annotation.name == "constructor"
                ? "`@constructor` goes on a `shape` and generates its `new(...)` constructor."
                : annotation.name == "test"
                    ? "`@test` goes on a top-level `fn`."
                    : "`@deprecated` goes on a `fn` or a method.";
        // failAt needs a token; rebuild the message through the
        // recorded span by failing at the current position is wrong,
        // so throw the diagnostic directly with the annotation span.
        throw DiagnosticError(
            "Parsing failed.",
            std::vector<Diagnostic>{Diagnostic{
                "parse",
                "Annotation '@" + annotation.name + "' cannot be used on a " +
                    targetKind + ". Hint: " + remedy,
                annotation.span}});
    }
}

std::unique_ptr<Decl> Parser::parseDeclaration() {
    std::vector<Annotation> annotations = parseAnnotations();
    if (annotations.empty() && check(TokenKind::Identifier)) {
        const std::string word = peek().text;
        if (isBuiltinAnnotation(word) || word == "derive" || word == "inline") {
            failAtCurrent(
                "Annotations start with '@': write `@" + word +
                "`, not `" + word + "`. The builtin annotations are "
                "`@constructor`, `@test`, and `@deprecated`.");
        }
    }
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
        validateAnnotations(annotations, "fn");
        auto fn = parseFnDeclaration();
        fn->isShared = isShared;
        fn->annotations = std::move(annotations);
        return fn;
    }
    if (match(TokenKind::KwShape)) {
        validateAnnotations(annotations, "shape");
        auto shape = parseShapeDeclaration(isViewShape);
        shape->isShared = isShared;
        shape->annotations = annotations;
        if (shape->hasAnnotation("constructor")) {
            if (shape->isViewShape || !shape->typeParams.empty()) {
                throw DiagnosticError(
                    "Parsing failed.",
                    std::vector<Diagnostic>{Diagnostic{
                        "parse",
                        "`@constructor` is not supported on a " +
                            std::string(shape->isViewShape ? "view shape" : "generic shape") +
                            " yet. Hint: write `implements " + shape->name +
                            " { fn new(...) }` by hand for this shape.",
                        shape->annotations.front().span}});
            }
            // Generate `implements Name { fn new(fields...) -> Name {
            // return Name { field: field } } }` in this module, so
            // the shape-literal locality rule is not loosened. A
            // hand-written duplicate `new` is the ordinary duplicate
            // method error in semantic analysis.
            auto impl = std::make_unique<ImplementsDecl>();
            impl->span = shape->annotations.front().span;
            impl->typeName = shape->name;
            auto ctor = std::make_unique<FnDecl>();
            ctor->span = shape->annotations.front().span;
            ctor->name = "new";
            auto init = std::make_unique<ShapeInitExpr>();
            init->span = ctor->span;
            init->name = shape->name;
            for (const auto& field : shape->fields) {
                FnParam param;
                param.span = field.span;
                param.name = field.name;
                param.type = cloneTypeNode(*field.type);
                ctor->params.push_back(std::move(param));
                ShapeInitField initField;
                initField.span = field.span;
                initField.name = field.name;
                auto value = std::make_unique<IdentExpr>();
                value->span = field.span;
                value->name = field.name;
                initField.value = std::move(value);
                init->fields.push_back(std::move(initField));
            }
            auto returnType = std::make_unique<TypeNode>();
            returnType->span = ctor->span;
            returnType->name = shape->name;
            ctor->returnType = std::move(returnType);
            auto body = std::make_unique<BlockStmt>();
            body->span = ctor->span;
            auto ret = std::make_unique<ReturnStmt>();
            ret->span = ctor->span;
            ret->value = std::move(init);
            body->statements.push_back(std::move(ret));
            ctor->body = std::move(body);
            impl->methods.push_back(std::move(ctor));
            pendingDecls.push_back(std::move(impl));
        }
        return shape;
    }
    if (match(TokenKind::KwChoice)) {
        if (isViewShape) {
            failAt(previous(), "'view' may only be used with 'shape'.");
        }
        validateAnnotations(annotations, "choice");
        auto choice = parseChoiceDeclaration();
        choice->isShared = isShared;
        choice->annotations = std::move(annotations);
        return choice;
    }
    if (isViewShape) {
        failAt(previous(), "Expected 'shape' after 'view'.");
    }
    if (match(TokenKind::KwImplements)) {
        validateAnnotations(annotations, "implements");
        auto impl = parseImplementsDeclaration();
        impl->annotations = std::move(annotations);
        return impl;
    }
    if (match(TokenKind::KwContract)) {
        validateAnnotations(annotations, "contract");
        auto contract = parseContractDeclaration();
        contract->annotations = std::move(annotations);
        return contract;
    }
    if (match(TokenKind::KwStatic)) {
        validateAnnotations(annotations, "static");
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
        stat->annotations = std::move(annotations);
        return stat;
    }
    if (!annotations.empty()) {
        failAtCurrent(
            "Expected a declaration after the annotation, for example "
            "`@constructor shape Name { ... }` or `@test fn name() { ... }`.");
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
        consumeNameToken("Expected a scope name like [s] for the view shape.");
        shape->scopeParamName = previous().text;
        consume(TokenKind::RBracket, "Expected ']' after the view shape scope name.");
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
        std::vector<Annotation> annotations = parseAnnotations();
        if (!match(TokenKind::KwFn)) {
            failAtCurrent("Expected 'fn' inside 'implements' block");
        }
        validateAnnotations(annotations, "method");
        auto fn = parseFnDeclaration();
        fn->annotations = std::move(annotations);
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
        std::vector<Annotation> annotations = parseAnnotations();
        if (!match(TokenKind::KwFn)) {
            failAtCurrent("Expected 'fn' inside 'contract' block");
        }
        validateAnnotations(annotations, "method");
        auto fn = parseFnDeclaration();
        fn->annotations = std::move(annotations);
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
                    // Choice payloads are positional only (Setya,
                    // 2026-12-19): `circle(Float64)`, never
                    // `circle(radius: Float64)`. A name followed by
                    // ':' is the named form; name it and point at
                    // the shape wrapper instead of failing generically.
                    if (check(TokenKind::Identifier) &&
                        checkAhead(1, TokenKind::Colon)) {
                        const Token payloadName = peek();
                        failAt(payloadName,
                               "Choice payloads are positional and have no names: "
                               "write the payload type only, for example "
                               "`" + variant.tag + "(Float64)`, not `" +
                                   variant.tag + "(" + payloadName.text +
                                   ": Float64)`. Hint: when a payload needs named "
                                   "fields, wrap it in a shape, for example "
                                   "`" + variant.tag + "(Circle)` with "
                                   "`shape Circle { " + payloadName.text +
                                   ": Float64 }`.");
                    }
                    FnParam payload;
                    payload.span = spanFromToken(peek());
                    payload.type = parseType();
                    variant.payloads.push_back(std::move(payload));
                } while (match(TokenKind::Comma));
            }
            consume(TokenKind::RParen, "Expected ')' after payloads");
        }

        choice->variants.push_back(std::move(variant));
        match(TokenKind::Comma);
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
                failAt(previous(), "`ref mut[s]` is not supported. Scoped views are written `ref[s]`.");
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
        } else if (type->name == "Pool") {
            // Pool[T, N]: payload type plus a compile-time capacity
            // literal, like Array[T, N]. A missing or non-literal
            // capacity is left for sema to reject by name, so parse
            // what is there instead of failing in the parser.
            consume(TokenKind::LBracket, "Expected '[' after Pool");
            if (!check(TokenKind::RBracket)) {
                type->params.push_back(parseType());
                if (match(TokenKind::Comma)) {
                    if (match(TokenKind::IntLiteral)) {
                        auto capacity = std::make_unique<TypeNode>();
                        capacity->span = spanFromToken(previous());
                        capacity->name = previous().text;
                        capacity->isIntegerConst = true;
                        capacity->integerConstValue = previous().text;
                        type->params.push_back(std::move(capacity));
                    } else {
                        type->params.push_back(parseType());
                    }
                    while (match(TokenKind::Comma)) {
                        type->params.push_back(parseType());
                    }
                }
            }
            consume(TokenKind::RBracket, "Expected ']' after Pool type arguments.");
        } else {
            type->params = parseBracketTypeArguments();
        }
    }

    return type;
}

} // namespace claw::frontend
