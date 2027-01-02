#include "claw_frontend/parser/parser_internal.h"

#include <iterator>
#include <utility>

namespace claw::frontend {

using namespace parser_detail;

ImportItem Parser::parseImportItem() {
    ImportItem item;
    consumeNameToken("Expected import item name");
    item.name = previous().text;
    item.span = spanFromToken(previous());
    if (match(TokenKind::KwAs)) {
        consumeNameToken("Expected import alias after 'as'");
        item.alias = previous().text;
        item.aliasSpan = spanFromToken(previous());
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
    imp.pathSpan = spanFromToken(previous());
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
        const SourceSpan segmentSpan = spanFromToken(previous());
        if (segmentSpan.line == imp.pathSpan.line) {
            imp.pathSpan.length =
                segmentSpan.column + segmentSpan.length -
                imp.pathSpan.column;
        }
    }

    if (match(TokenKind::KwAs)) {
        consumeNameToken("Expected module alias after 'as'");
        imp.alias = previous().text;
        imp.aliasSpan = spanFromToken(previous());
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

bool Parser::collectDocumentation(
    std::optional<std::string>& documentation, SourceSpan& span) {
    bool collected = false;
    while (match(TokenKind::DocComment)) {
        const Token& token = previous();
        if (!documentation.has_value()) {
            span = spanFromToken(token);
            documentation = std::string{};
        } else {
            *documentation += '\n';
        }
        std::string line = token.text;
        if (!line.empty() && line.front() == ' ') {
            line.erase(line.begin());
        }
        *documentation += line;
        collected = true;
    }
    return collected;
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
    activeDocWarnings = &module->warnings;
    std::optional<std::string> pendingDocumentation;
    SourceSpan pendingDocumentationSpan;
    const auto hasPendingDocumentation = [&] {
        return pendingDocumentation.has_value();
    };

    while (!isAtEnd()) {
        if (collectDocumentation(pendingDocumentation,
                                 pendingDocumentationSpan)) {
            continue;
        }

        const size_t beforeDecl = pos;
        try {
            if (match(TokenKind::KwImport) ||
                (check(TokenKind::KwShare) &&
                 checkAhead(1, TokenKind::KwImport))) {
                const bool shared = check(TokenKind::KwShare);
                if (shared) {
                    advance(); // share
                    advance(); // import
                }
                auto imp = parseImportDeclaration();
                imp.isShared = shared;
                if (hasPendingDocumentation()) {
                    // A `///` above an import belongs to that
                    // import: it must not jump over it onto the
                    // next declaration, and above a `share
                    // import` it is the re-export's own
                    // documentation, not an orphan.
                    if (shared) {
                        imp.documentation = pendingDocumentation;
                        imp.documentationSpan =
                            pendingDocumentationSpan;
                    } else {
                        Diagnostic warning{
                            "doc",
                            "Documentation comment on non-share import '" +
                                imp.modulePath +
                                "' will not be included by `claw doc`.",
                            pendingDocumentationSpan};
                        warning.severity =
                            DiagnosticSeverity::Warning;
                        module->warnings.push_back(
                            std::move(warning));
                    }
                    pendingDocumentation.reset();
                    pendingDocumentationSpan = {};
                }
                module->imports.push_back(std::move(imp));
                continue;
            }

            auto decl = parseDeclaration();
            if (decl) {
                if (hasPendingDocumentation()) {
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
                    pendingDocumentation.reset();
                    pendingDocumentationSpan = {};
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

    if (hasPendingDocumentation()) {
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

// The closed builtin annotation list (PRD sections 15 and 22).
// Adding a name here is a language decision, not a parser
// convenience: an annotation outside the list stays unknown
// until its design is ratified. `@derive(Show, Default)` joined the list
// with the final decisions of 2026-12-19 (point 3); `@since`
// joined it with the compatibility decision of 2027-01-01,
// which also gave `@deprecated` its named fields.
bool isBuiltinAnnotation(const std::string& name) {
    return name == "constructor" || name == "test" ||
           name == "since" || name == "deprecated" ||
           name == "derive";
}

const char* builtinAnnotationList() {
    return "`@constructor`, `@test`, `@since(...)`, "
           "`@deprecated(...)`, and `@derive(Show, Default)`";
}

// The one tutor example for `@since`/`@deprecated`, shared by
// every parser diagnostic that shows the form. Derived from
// the compat policy table so the example can never name an
// edition the compiler itself rejects (it once tutored the
// annual name "2026" while 0.x editions are language versions).
std::string compatAnnotationForm(bool isSince) {
    const std::string edition = compat::currentEdition();
    const std::string version =
        compat::editionLanguageVersion(edition)->str();
    if (isSince) {
        return "`@since(version = \"" + version +
               "\", edition = \"" + edition +
               "\", description = \"...\")`";
    }
    const std::string removed =
        compat::nextBreakingRelease(
            *compat::editionLanguageVersion(edition))
            .str();
    return "`@deprecated(since = \"" + version +
           "\", removed_in = \"" + removed +
           "\", replacement = \"...\", description = \"...\")`";
}

// Validate the named fields of one `@since`/`@deprecated`
// annotation (compatibility decision 2027-01-01). Returns the
// tutor diagnostic, or empty when the fields are well-formed.
// Field presence/duplicates and the string-literal form are
// checked while parsing; this checks the closed field list and
// the version/edition values against the policy in compat.h.
std::string compatAnnotationError(const Annotation& annotation) {
    const bool isSince = annotation.name == "since";
    const std::vector<std::string> knownFields =
        isSince ? std::vector<std::string>{"version", "edition",
                                           "description"}
                : std::vector<std::string>{"since", "removed_in",
                                           "replacement",
                                           "description"};
    const std::string form = compatAnnotationForm(isSince);
    for (const auto& [field, value] : annotation.namedArgs) {
        bool known = false;
        for (const auto& candidate : knownFields) {
            known = known || candidate == field;
        }
        if (!known) {
            std::string list;
            for (const auto& candidate : knownFields) {
                if (!list.empty()) list += ", ";
                list += "`" + candidate + "`";
            }
            return "Unknown field '" + field + "' in '@" +
                   annotation.name + "(...)'. Hint: the fields are " +
                   list + ", for example " + form + ".";
        }
        const bool versionField =
            field == "version" || field == "since" ||
            field == "removed_in";
        if (versionField && !compat::parseVersion(value)) {
            return "Field '" + field + "' of '@" + annotation.name +
                   "' must be a version like \"0.4.0\" "
                   "(MAJOR.MINOR.PATCH), not \"" +
                   value + "\". Hint: write " + form + ".";
        }
        if (field == "edition" && !compat::isKnownEdition(value)) {
            return "Field 'edition' of '@since' names edition \"" +
                   value +
                   "\", which this compiler does not know. Hint: "
                   "the known editions are " +
                   compat::knownEditionsList() +
                   "; write the edition the API appeared in, for "
                   "example " +
                   form + ".";
        }
        if (field == "replacement" && value.empty()) {
            return "Field 'replacement' of '@deprecated' is empty. "
                   "Hint: name the API to migrate to, for example " +
                   form + ", or drop the field.";
        }
    }
    if (isSince) {
        const auto version = annotation.field("version");
        const auto edition = annotation.field("edition");
        if (!version && !edition) {
            return "Annotation '@since' needs a `version` and/or an "
                   "`edition` field to date the API; `description` "
                   "alone does not. Hint: write " +
                   form + ".";
        }
        if (version && edition) {
            const auto parsed = compat::parseVersion(*version);
            const auto editionVersion =
                compat::editionLanguageVersion(*edition);
            if (parsed && editionVersion &&
                *parsed > *editionVersion) {
                return "Annotation '@since' dates this API to "
                       "version " +
                       *version + " but edition \"" + *edition +
                       "\" targets language version " +
                       editionVersion->str() +
                       ". Hint: make the fields agree, for example " +
                       form + ".";
            }
        }
        return {};
    }
    const auto since = annotation.field("since");
    const auto removed = annotation.field("removed_in");
    if (since && removed) {
        const auto sinceVersion = compat::parseVersion(*since);
        const auto removedVersion = compat::parseVersion(*removed);
        if (sinceVersion && removedVersion) {
            const compat::Version expected =
                compat::nextBreakingRelease(*sinceVersion);
            if (!(*removedVersion == expected)) {
                return "Annotation '@deprecated' removes this API "
                       "in " +
                       *removed + " after deprecating it in " +
                       *since +
                       ", but deprecation lasts exactly one "
                       "release. Hint: set removed_in = \"" +
                       expected.str() +
                       "\" (the next breaking release), or move "
                       "`since` so the window is one release.";
            }
        }
    }
    return {};
}

std::unique_ptr<TypeNode> cloneTypeNode(const TypeNode& type) {
    auto copy = std::make_unique<TypeNode>();
    copy->span = type.span;
    copy->name = type.name;
    copy->isIntegerConst = type.isIntegerConst;
    copy->integerConstValue = type.integerConstValue;
    copy->isTuple = type.isTuple;
    copy->isRawForeign = type.isRawForeign;
    copy->isFnType = type.isFnType;
    if (type.fnReturnType) {
        copy->fnReturnType = cloneTypeNode(*type.fnReturnType);
    }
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
                "`@constructor`, `@test`, `@since(...)`, or "
                "`@deprecated(...)`.");
        }
        advance();
        const Token nameToken = previous();
        Annotation annotation;
        annotation.span = spanFromToken(atToken);
        annotation.span.length = 1 + nameToken.text.size();
        annotation.name = nameToken.text;
        if (!isBuiltinAnnotation(annotation.name)) {
            failAtSpan(annotation.span,
                   "Unknown annotation '@" + annotation.name +
                       "'. Cat has only the compiler-builtin annotations " +
                       builtinAnnotationList() +
                       "; an unknown "
                       "annotation is an error, never ignored. Hint: check the "
                       "spelling, or remove the annotation.");
        }
        if (annotation.name == "derive") {
            // `@derive(Show, Default)`: the argument list names the
            // contracts to derive; semantic analysis checks that
            // each one is derivable and every field satisfies it.
            if (!match(TokenKind::LParen)) {
                failAt(nameToken,
                       "Annotation '@derive' needs the contracts to derive "
                       "in parentheses, for example `@derive(Show, Default)`.");
            }
            if (check(TokenKind::RParen)) {
                failAtCurrent(
                    "Annotation '@derive' needs at least one contract, "
                    "for example `@derive(Show)` or `@derive(Show, Default)`.");
            }
            do {
                consumeNameToken("Expected a contract name inside '@derive(...)'");
                const std::string arg = canonicalTypeSpelling(previous().text);
                for (const auto& existing : annotation.args) {
                    if (existing == arg) {
                        failAt(previous(),
                               "Duplicate contract '" + arg +
                                   "' in '@derive(...)'. Hint: list each "
                                   "contract once, for example "
                                   "`@derive(Show, Default)`.");
                    }
                }
                annotation.args.push_back(arg);
            } while (match(TokenKind::Comma));
            consume(TokenKind::RParen, "Expected ')' after '@derive(...)' contracts");
        } else if (annotation.name == "since" ||
                   annotation.name == "deprecated") {
            // `@since(...)` / `@deprecated(...)`: named string
            // fields only, each at most once. The bare
            // `@deprecated` form stays valid (it warns without
            // dates); a bare `@since` dates nothing and is
            // rejected.
            const std::string form =
                compatAnnotationForm(annotation.name == "since");
            if (!match(TokenKind::LParen)) {
                if (annotation.name == "since") {
                    failAt(nameToken,
                           "Annotation '@since' needs its fields "
                           "in parentheses, for example " +
                               form + ".");
                }
            } else {
                if (check(TokenKind::RParen)) {
                    failAtCurrent(
                        "Annotation '@" + annotation.name +
                        "' needs at least one field inside the "
                        "parentheses, for example " +
                        form + ".");
                }
                do {
                    if (!check(TokenKind::Identifier)) {
                        failAtCurrent(
                            "Expected a field name inside '@" +
                            annotation.name +
                            "(...)', for example " + form + ".");
                    }
                    advance();
                    const Token fieldToken = previous();
                    for (const auto& existing :
                         annotation.namedArgs) {
                        if (existing.first == fieldToken.text) {
                            failAt(fieldToken,
                                   "Duplicate field '" +
                                       fieldToken.text + "' in '@" +
                                       annotation.name +
                                       "(...)'. Hint: state each "
                                       "field once, for example " +
                                       form + ".");
                        }
                    }
                    consume(TokenKind::Equal,
                            "Expected '=' after the '" +
                                fieldToken.text + "' field of '@" +
                                annotation.name +
                                "(...)', for example " + form + ".");
                    if (!check(TokenKind::StringLiteral)) {
                        failAtCurrent(
                            "Field '" + fieldToken.text + "' of '@" +
                            annotation.name +
                            "' takes a string literal, for "
                            "example " +
                            form + ".");
                    }
                    advance();
                    annotation.namedArgs.emplace_back(
                        fieldToken.text, previous().text);
                } while (match(TokenKind::Comma));
                consume(TokenKind::RParen,
                        "Expected ')' after '@" + annotation.name +
                            "(...)' fields");
            }
            if (const std::string error =
                    compatAnnotationError(annotation);
                !error.empty()) {
                failAtSpan(annotation.span, error);
            }
        } else if (check(TokenKind::LParen)) {
            failAt(nameToken,
                   "Annotation '@" + annotation.name +
                       "' takes no arguments. Hint: write it without "
                       "parentheses, for example `@" + annotation.name + "`.");
        }
        for (const auto& existing : annotations) {
            if (existing.name == annotation.name) {
                failAtSpan(annotation.span,
                       "Duplicate annotation '@" + annotation.name +
                           "'. Hint: keep one `@" + annotation.name + "`.");
            }
        }
        // The span covers the whole annotation when it sits on
        // one line, so a field diagnostic underlines the form
        // the user wrote, not only `@name`.
        if (previous().line == annotation.span.line) {
            annotation.span.length =
                previous().column + previous().length -
                annotation.span.column;
        }
        annotations.push_back(std::move(annotation));
    }
    // `@since` and `@deprecated` together must tell one story:
    // an API cannot be deprecated (or removed) in or before the
    // release that introduced it.
    const Annotation* since = nullptr;
    const Annotation* deprecated = nullptr;
    for (const auto& annotation : annotations) {
        if (annotation.name == "since") since = &annotation;
        if (annotation.name == "deprecated") deprecated = &annotation;
    }
    if (since && deprecated) {
        const auto sinceVersion = since->field("version")
            ? compat::parseVersion(*since->field("version"))
            : std::nullopt;
        for (const char* fieldName : {"since", "removed_in"}) {
            const auto value = deprecated->field(fieldName);
            if (!sinceVersion || !value) continue;
            const auto parsed = compat::parseVersion(*value);
            if (parsed && *parsed <= *sinceVersion) {
                failAtSpan(
                    deprecated->span,
                    "Annotation '@deprecated' dates '" +
                        std::string(fieldName) + "' to " + *value +
                        ", but '@since' introduces this API in " +
                        sinceVersion->str() +
                        ". Hint: deprecate it in a later release "
                        "than the one that introduced it.");
            }
        }
    }
    return annotations;
}

void Parser::validateAnnotations(
    const std::vector<Annotation>& annotations, const std::string& targetKind) {
    for (const auto& annotation : annotations) {
        const bool compatTarget =
            targetKind == "fn" || targetKind == "method" ||
            targetKind == "shape" || targetKind == "choice" ||
            targetKind == "contract" || targetKind == "static";
        const bool allowed =
            (annotation.name == "constructor" && targetKind == "shape") ||
            (annotation.name == "derive" &&
             (targetKind == "shape" || targetKind == "choice")) ||
            (annotation.name == "test" && targetKind == "fn") ||
            ((annotation.name == "since" ||
              annotation.name == "deprecated") &&
             compatTarget);
        if (allowed) {
            continue;
        }
        const std::string remedy =
            annotation.name == "constructor"
                ? "`@constructor` goes on a `shape` and generates its `new(...)` constructor."
                : annotation.name == "derive"
                    ? "`@derive(Show, Default)` goes on a `shape` or `choice` "
                      "and derives the named contracts from its fields."
                    : annotation.name == "test"
                        ? "`@test` goes on a top-level `fn`."
                        : "`@" + annotation.name +
                              "` goes on a `fn`, a method, a "
                              "`shape`, a `choice`, a `contract`, "
                              "or a `static` — the declarations "
                              "that form an API surface.";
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

namespace {

// `@test` signature contract. PRD section 15 and SPEC name `@test`
// on a top-level `fn` as a test entry point (a dead-code root) but
// ratify no runner and no pass/fail meaning for a returned value,
// so the only accepted shape is the one a runner could call with
// no invented semantics: no parameters, no type parameters, and a
// `Unit` return (written `-> Unit`, `-> ()`, or omitted). A `Bool`
// return is rejected like any other value: nothing yet defines
// what `false` would do, and silently ignoring it is the bug this
// closes. `main` is the program entry point, not a test.
void validateTestSignature(const std::vector<Annotation>& annotations,
                           const FnDecl& fn) {
    const Annotation* test = nullptr;
    for (const auto& annotation : annotations) {
        if (annotation.name == "test") {
            test = &annotation;
        }
    }
    if (test == nullptr) {
        return;
    }
    const std::string form =
        "Hint: write it as `@test fn " +
        (fn.name == "main" ? std::string("check_something") : fn.name) +
        "() { ... }` with no parameters and no return value.";
    auto fail = [&](const std::string& message, const SourceSpan& span) {
        throw DiagnosticError(
            "Parsing failed.",
            std::vector<Diagnostic>{Diagnostic{"parse", message, span}});
    };
    if (fn.name == "main") {
        fail("Annotation '@test' cannot be used on 'main': 'main' is "
             "the program entry point, not a test. " +
                 form,
             test->span);
    }
    if (!fn.typeParams.empty()) {
        fail("A '@test' function cannot be generic: '" + fn.name +
                 "' declares type parameters, and a test entry point "
                 "is called with no type arguments. " +
                 form,
             test->span);
    }
    if (!fn.params.empty()) {
        fail("A '@test' function cannot take parameters: '" + fn.name +
                 "' declares '" + fn.params.front().name +
                 "', and a test entry point is called with no "
                 "arguments. " +
                 form,
             fn.params.front().span);
    }
    if (fn.returnType) {
        const TypeNode& ret = *fn.returnType;
        const bool isUnit =
            (ret.name == "Unit" && ret.params.empty() &&
             ret.viewKind.empty() && !ret.isFnType) ||
            (ret.isTuple && ret.params.empty());
        if (!isUnit) {
            const std::string shown =
                ret.isTuple ? std::string("a tuple")
                            : (ret.viewKind.empty()
                                   ? ret.name
                                   : ret.viewKind + " " + ret.name);
            fail("A '@test' function cannot return '" + shown +
                     "': a test entry point returns 'Unit', and no "
                     "returned value (not even 'Bool') has a defined "
                     "pass/fail meaning yet. " +
                     form,
                 ret.span);
        }
    }
}

} // namespace

std::unique_ptr<Decl> Parser::parseDeclaration() {
    std::vector<Annotation> annotations = parseAnnotations();
    if (annotations.empty() && check(TokenKind::Identifier)) {
        const std::string word = peek().text;
        if (isBuiltinAnnotation(word)) {
            failAtCurrent(
                "Annotations start with '@': write `@" + word +
                "`, not `" + word + "`. The builtin annotations are " +
                    builtinAnnotationList() + ".");
        }
    }
    bool isShared = match(TokenKind::KwShare);
    const bool isViewShape = (check(TokenKind::KwView) || (check(TokenKind::Identifier) && peek().text == "view")) &&
                             checkAhead(1, TokenKind::KwShape);
    if (isViewShape) {
        advance();
    }

    if (match(TokenKind::KwForeign)) {
        // `foreign c { fn name(...) -> T }` (PRD section 15, decided
        // final in section 22.6): signatures live only in code;
        // claw.toml keeps linking options only. Each signature is a
        // body-less FnDecl flagged isForeignC; sema registers it as a
        // raw-only external contract, callable only inside `raw { }`.
        const Token foreignToken = previous();
        if (!annotations.empty()) {
            failAt(foreignToken,
                   "Annotations cannot be used on a `foreign c` block. "
                   "Hint: remove the annotation; foreign signatures are "
                   "plain `fn name(...) -> Type` declarations.");
        }
        if (isShared) {
            failAt(foreignToken,
                   "`share` cannot be combined with `foreign c`: a foreign "
                   "signature is module-local and is reached through a safe "
                   "wrapper. Hint: write `share fn wrapper(...)` that calls "
                   "the foreign function inside `raw { }`.");
        }
        if (isViewShape) {
            failAt(foreignToken, "'view' may only be used with 'shape'.");
        }
        if (!check(TokenKind::Identifier)) {
            failAtCurrent(
                "Expected a language name after 'foreign', for example "
                "`foreign c { fn abs(value: Int32) -> Int32 }`.");
        }
        advance();
        const Token languageToken = previous();
        if (languageToken.text != "c") {
            failAt(languageToken,
                   "Only `foreign c` is supported; `foreign " +
                       languageToken.text +
                       "` is not a Cat declaration. Hint: declare C "
                       "signatures in `foreign c { ... }` and wrap them in "
                       "a safe Cat function.");
        }
        consume(TokenKind::LBrace, "Expected '{' to start the `foreign c` block");
        if (check(TokenKind::RBrace)) {
            failAtCurrent(
                "A `foreign c` block must declare at least one function "
                "signature, for example `foreign c { fn abs(value: Int32) "
                "-> Int32 }`.");
        }
        std::vector<std::unique_ptr<FnDecl>> foreignFns;
        while (!check(TokenKind::RBrace) && !isAtEnd()) {
            if (check(TokenKind::At)) {
                failAtCurrent(
                    "Annotations cannot be used on a `foreign c` signature. "
                    "Hint: remove the annotation; foreign signatures are "
                    "plain `fn name(...) -> Type` declarations.");
            }
            if (match(TokenKind::KwShare)) {
                failAt(previous(),
                       "`share` cannot be used on a `foreign c` signature: "
                       "a foreign signature is module-local and is reached "
                       "through a safe wrapper function.");
            }
            if (!match(TokenKind::KwFn)) {
                failAtCurrent(
                    "Expected a function signature inside the `foreign c` "
                    "block, for example `fn abs(value: Int32) -> Int32`.");
            }
            auto fn = parseFnDeclaration();
            if (!fn->typeParams.empty() ||
                !fn->bounds.empty()) {
                // A `foreign c` entry names one concrete C
                // function; there is no generic C symbol to
                // monomorphize. The generic spelling used
                // to pass `check` (with concrete parameter
                // types) and only fail native admission, so
                // reject it here by name like the generic
                // method form.
                throw DiagnosticError(
                    "Parsing failed.",
                    std::vector<Diagnostic>{Diagnostic{
                        "parse",
                        "Generic `foreign c` signatures are not "
                        "supported: '" +
                            fn->name +
                            "[...]' cannot declare type "
                            "parameters, because a `foreign c` "
                            "entry names one concrete C "
                            "function. Hint: declare the exact "
                            "concrete signature you call, for "
                            "example `fn abs(value: Int32) -> "
                            "Int32`, and put any generic logic "
                            "in a safe wrapper `fn`.",
                        fn->span}});
            }
            if (fn->body) {
                throw DiagnosticError(
                    "Parsing failed.",
                    std::vector<Diagnostic>{Diagnostic{
                        "parse",
                        "Foreign function '" + fn->name +
                            "' cannot have a body: a `foreign c` entry is "
                            "only a signature, and the implementation is "
                            "the C function it names. Hint: remove the "
                            "body, or move the implementation into a "
                            "regular Cat `fn` outside the block.",
                        fn->span}});
            }
            for (const auto& param : fn->params) {
                if (param.isSelf) {
                    throw DiagnosticError(
                        "Parsing failed.",
                        std::vector<Diagnostic>{Diagnostic{
                            "parse",
                            "Foreign function '" + fn->name +
                                "' cannot take a `self` receiver: C "
                                "functions are free functions. Hint: pass "
                                "the receiver as an ordinary parameter, or "
                                "wrap the call in a method.",
                            param.span}});
                }
            }
            fn->isForeignC = true;
            foreignFns.push_back(std::move(fn));
        }
        consume(TokenKind::RBrace, "Expected '}' to end the `foreign c` block");
        auto first = std::move(foreignFns.front());
        for (size_t i = 1; i < foreignFns.size(); ++i) {
            pendingDecls.push_back(std::move(foreignFns[i]));
        }
        return first;
    }
    if (match(TokenKind::KwFn)) {
        if (isViewShape) {
            failAt(previous(), "'view' may only be used with 'shape'.");
        }
        validateAnnotations(annotations, "fn");
        auto fn = parseFnDeclaration();
        validateTestSignature(annotations, *fn);
        if (fn->name == "main") {
            for (const auto& annotation : annotations) {
                if (annotation.name == "since" ||
                    annotation.name == "deprecated") {
                    failAtSpan(
                        annotation.span,
                        "Annotation '@" + annotation.name +
                            "' cannot be used on 'main': 'main' is "
                            "the program entry point, not an API "
                            "other code calls. Hint: date the "
                            "library declarations 'main' calls "
                            "instead.");
                }
            }
        }
        fn->isShared = isShared;
        fn->annotations = std::move(annotations);
        return fn;
    }
    if (match(TokenKind::KwShape)) {
        validateAnnotations(annotations, "shape");
        auto shape = parseShapeDeclaration(isViewShape);
        shape->isShared = isShared;
        shape->annotations = annotations;
        if (activeDocWarnings) {
            for (const auto& field : shape->fields) {
                if (field.documentation.has_value() &&
                    !(shape->isShared && field.isShared)) {
                    Diagnostic warning{
                        "doc",
                        "Documentation comment on non-share field '" +
                            field.name +
                            "' will not be included by `claw doc`.",
                        field.documentationSpan};
                    warning.severity = DiagnosticSeverity::Warning;
                    activeDocWarnings->push_back(std::move(warning));
                }
            }
        }
        if (shape->hasAnnotation("constructor")) {
            if (shape->isViewShape || !shape->typeParams.empty()) {
                throw DiagnosticError(
                    "Parsing failed.",
                    std::vector<Diagnostic>{Diagnostic{
                        "parse",
                        "`@constructor` is not supported on a " +
                            std::string(shape->isViewShape ? "view shape" : "generic shape") +
                            " yet. Hint: " +
                            (shape->isViewShape
                                 ? "construct it with a literal inside a "
                                   "`scope` in this module, or write a factory "
                                   "function here that takes the scoped fields "
                                   "and returns `" + shape->name + "[s]`."
                                 : "write a concrete constructor by hand, for "
                                   "example `implements " + shape->name +
                                       "[Int32] { " +
                                       (shape->isShared ? "share " : "") +
                                       "fn new(...) -> " + shape->name +
                                       "[Int32] { ... } }`, one per concrete "
                                       "instantiation you construct; a generic "
                                       "`implements " + shape->name +
                                       "[T]` constructor cannot build the "
                                       "literal yet."),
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
            for (const auto& annotation : shape->annotations) {
                if (annotation.name == "constructor") {
                    ctor->span = annotation.span;
                }
                // The generated constructor is part of the
                // shape's API surface: it carries the shape's
                // dating metadata, so `Name.new(...)` gates
                // exactly like naming the shape.
                if (annotation.name == "since" ||
                    annotation.name == "deprecated") {
                    ctor->annotations.push_back(annotation);
                }
            }
            ctor->isGeneratedConstructor = true;
            ctor->name = "new";
            // A shared shape exports its generated constructor:
            // `Point.new(...)` is the one construction path from
            // another module (PRD section 1).
            ctor->isShared = shape->isShared;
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
        if (!choice->isShared && activeDocWarnings) {
            for (const auto& variant : choice->variants) {
                if (variant.documentation.has_value()) {
                    Diagnostic warning{
                        "doc",
                        "Documentation comment on variant '" +
                            variant.tag + "' of non-share choice '" +
                            choice->name +
                            "' will not be included by `claw doc`.",
                        variant.documentationSpan};
                    warning.severity = DiagnosticSeverity::Warning;
                    activeDocWarnings->push_back(std::move(warning));
                }
            }
        }
        return choice;
    }
    if (isViewShape) {
        failAt(previous(), "Expected 'shape' after 'view'.");
    }
    if (match(TokenKind::KwImplements)) {
        if (isShared) {
            failAt(previous(),
                   "`share` cannot be used on an `implements` block: "
                   "an `implements` block is not an importable item, "
                   "so `share` would have no effect. Hint: remove "
                   "`share`; an implementation exports with its "
                   "`share shape` and `share contract`.");
        }
        validateAnnotations(annotations, "implements");
        auto impl = parseImplementsDeclaration();
        impl->annotations = std::move(annotations);
        return impl;
    }
    if (match(TokenKind::KwContract)) {
        // `share contract` exports the contract itself (ratified design decision,
        // 2026-12-22): importers may name it in bounds and
        // implement it for their own types, and manual
        // implementations in the defining module travel with it.
        validateAnnotations(annotations, "contract");
        auto contract = parseContractDeclaration();
        contract->isShared = isShared;
        contract->annotations = std::move(annotations);
        if (!contract->isShared && activeDocWarnings) {
            for (const auto& method : contract->methods) {
                if (method->documentation.has_value()) {
                    Diagnostic warning{
                        "doc",
                        "Documentation comment on method '" +
                            method->name +
                            "' of non-share contract '" +
                            contract->name +
                            "' will not be included by `claw doc`.",
                        method->documentationSpan};
                    warning.severity = DiagnosticSeverity::Warning;
                    activeDocWarnings->push_back(std::move(warning));
                }
            }
        }
        return contract;
    }
    if (match(TokenKind::KwStatic)) {
        validateAnnotations(annotations, "static");
        if (isShared) {
            failAt(previous(),
                   "`static` cannot be combined with `share`: a `static` "
                   "stays private to its module. Hint: expose it through a "
                   "shared function, for example `share fn get_count() "
                   "...`, and import that from other modules.");
        }
        auto stat = std::make_unique<StaticDecl>();
        stat->span = spanFromToken(previous());
        consumeNameToken("Expected static name");
        stat->name = previous().text;
        stat->nameSpan = spanFromToken(previous());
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

std::vector<TypeBound> Parser::parseBoundClause() {
    // The caller matched `with`. Bounds are a comma list of
    // `T: Contract` pairs; one parameter may repeat to carry
    // several contracts (`with T: Show, T: Default`). There is no
    // second spelling (Simple): no `+`, no bounds inside `[...]`.
    std::vector<TypeBound> bounds;
    do {
        TypeBound bound;
        consumeNameToken("Expected a type parameter name in the 'with' bound clause");
        bound.span = spanFromToken(previous());
        bound.param = previous().text;
        consume(TokenKind::Colon,
                "Expected ':' after type parameter '" + bound.param +
                    "' in the 'with' bound clause, for example `with " +
                    bound.param + ": Show`");
        consumeNameToken("Expected a contract name after ':' in the 'with' bound clause");
        bound.contract = canonicalTypeSpelling(previous().text);
        rejectQualifiedTypeName(previous(), bound.contract);
        if (check(TokenKind::LBracket)) {
            bound.contractArgs = parseBracketTypeArguments();
        }
        bounds.push_back(std::move(bound));
    } while (match(TokenKind::Comma));
    return bounds;
}

std::unique_ptr<FnDecl> Parser::parseFnDeclaration(bool allowGeneric) {
    auto fn = std::make_unique<FnDecl>();
    fn->span = spanFromToken(previous());

    consumeNameToken("Expected function name");
    fn->name = previous().text;
    fn->nameSpan = spanFromToken(previous());

    if (check(TokenKind::LBracket)) {
        if (!allowGeneric) {
            failAtCurrent(
                "Generic methods are not supported yet: '" + fn->name +
                "[...]' cannot declare its own type parameters. Hint: put "
                "the type parameters on the `implements` block, for "
                "example `implements Box[T] with Show with T: Show { ... }`, "
                "or move the logic to a generic top-level `fn`.");
        }
        // `fn print_all[T](items: Span[T]) with T: Show` (PRD section
        // 22 point 1): bounds live in the `with` clause after the
        // parameter list, never inside the brackets.
        advance();
        if (check(TokenKind::RBracket)) {
            failAtCurrent(
                "Generic function '" + fn->name +
                    "' declares no type parameters. Hint: write the "
                    "parameters inside the brackets, for example `fn " +
                    fn->name + "[T](value: T)`, or drop the brackets.");
        }
        do {
            consumeNameToken("Expected type parameter");
            fn->typeParams.push_back(previous().text);
        } while (match(TokenKind::Comma));
        consume(TokenKind::RBracket, "Expected ']' after type parameters");
    }

    consume(TokenKind::LParen, "Expected '(' for parameters");
    if (!check(TokenKind::RParen)) {
        do {
            if (check(TokenKind::DotDot) && checkAhead(1, TokenKind::Dot)) {
                // `...` (C variadic, e.g. printf): no variadic ABI
                // is ratified for `foreign c` (default argument
                // promotions, arity at the call site), and Cat
                // functions are fixed-arity. Name it instead of a
                // generic parameter-name error.
                failAtCurrent(
                    "Variadic parameters (`...`) are not supported: "
                    "`foreign c` signatures are fixed-arity until the "
                    "C variadic ABI (argument promotions, call-site "
                    "arity) is decided, and Cat functions take a fixed "
                    "parameter list. Hint: declare the exact fixed "
                    "signature you call, for example "
                    "`fn puts(s: raw CStr) -> Int32`.");
            }
            FnParam param;
            if (match(TokenKind::KwSelf)) {
                param.span = spanFromToken(previous());
                param.name = "self";
                param.isSelf = true;
                if (match(TokenKind::Colon)) {
                    if (match(TokenKind::KwRef)) {
                        auto selfType = std::make_unique<TypeNode>();
                        selfType->span = spanFromToken(previous());
                        selfType->viewKind = match(TokenKind::KwMut) ? "ref mut" : "ref";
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

    if (match(TokenKind::KwWith)) {
        if (!allowGeneric) {
            failAt(previous(),
                   "Methods cannot declare contract bounds of their own. "
                   "Hint: put the bound on the `implements` block, for "
                   "example `implements Box[T] with Show with T: Show { ... }`.");
        }
        fn->bounds = parseBoundClause();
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
    shape->nameSpan = spanFromToken(previous());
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
        // A `///` directly above a field documents that field
        // (the lexer only produces the token at top level and
        // directly inside a declaration body).
        std::optional<std::string> documentation;
        SourceSpan documentationSpan;
        collectDocumentation(documentation, documentationSpan);
        if (check(TokenKind::RBrace) || isAtEnd()) {
            if (documentation.has_value() && activeDocWarnings) {
                Diagnostic warning{
                    "doc",
                    "Documentation comment has no following "
                    "field declaration.",
                    documentationSpan};
                warning.severity = DiagnosticSeverity::Warning;
                activeDocWarnings->push_back(std::move(warning));
            }
            break;
        }
        ShapeField field;
        field.documentation = documentation;
        field.documentationSpan = documentationSpan;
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
    impl->typeName = canonicalTypeSpelling(previous().text);
    rejectQualifiedTypeName(previous(), impl->typeName);
    if (check(TokenKind::LBracket)) {
        // Target type arguments as written: `Box[T]` declares the
        // block generic over T, `Box[Int32]` implements for one
        // concrete instantiation. Semantic analysis tells the two
        // apart (a bare name that is not a known type is a type
        // parameter of this block).
        impl->targetArgs = parseBracketTypeArguments(true);
        for (const auto& arg : impl->targetArgs) {
            if (arg->params.empty() && arg->viewKind.empty() &&
                !arg->isTuple && !arg->isIntegerConst) {
                impl->typeParams.push_back(arg->name);
            }
        }
    }

    if (match(TokenKind::KwWith)) {
        // `implements Box[T] with Show with T: Show`: the first
        // `with` names the contract, the second is the bound clause
        // of PRD section 22 point 1. An inherent block may carry the
        // bound clause alone (`implements Box[T] with T: Show`),
        // which the `Name:` lookahead tells apart from a contract
        // name.
        const bool boundClauseOnly =
            check(TokenKind::Identifier) && checkAhead(1, TokenKind::Colon);
        if (boundClauseOnly) {
            impl->bounds = parseBoundClause();
        } else {
            consumeNameToken("Expected contract name after 'with'");
            impl->contractName = canonicalTypeSpelling(previous().text);
            rejectQualifiedTypeName(previous(), *impl->contractName);
            if (check(TokenKind::LBracket)) {
                impl->contractArgs = parseBracketTypeArguments();
            }
            if (match(TokenKind::KwWith)) {
                impl->bounds = parseBoundClause();
            }
        }
    }

    consume(TokenKind::LBrace, "Expected '{' to start implements body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        // A `///` directly above a method documents that method
        // (the lexer only produces the token at top level and
        // directly inside this block, so a `///` in a method
        // body stays an ordinary comment). Annotations may sit
        // between the comment and the method, as at top level.
        std::optional<std::string> documentation;
        SourceSpan documentationSpan;
        std::vector<Annotation> annotations;
        while (true) {
            if (collectDocumentation(documentation,
                                     documentationSpan)) {
                continue;
            }
            if (check(TokenKind::At)) {
                auto more = parseAnnotations();
                annotations.insert(annotations.end(),
                                   std::make_move_iterator(more.begin()),
                                   std::make_move_iterator(more.end()));
                continue;
            }
            break;
        }
        if (check(TokenKind::RBrace) || isAtEnd()) {
            if (documentation.has_value() && activeDocWarnings) {
                Diagnostic warning{
                    "doc",
                    "Documentation comment has no following "
                    "method declaration.",
                    documentationSpan};
                warning.severity = DiagnosticSeverity::Warning;
                activeDocWarnings->push_back(std::move(warning));
            }
            break;
        }
        // `share fn` inside an implements block exports that one
        // method with its shape (PRD section 1: from another module
        // construction is `Point.new(...)`, so `new` itself must be
        // shareable). The block as a whole stays unshareable.
        const bool methodShared = match(TokenKind::KwShare);
        if (!match(TokenKind::KwFn)) {
            failAtCurrent("Expected 'fn' inside 'implements' block");
        }
        validateAnnotations(annotations, "method");
        auto fn = parseFnDeclaration(false);
        fn->isShared = methodShared;
        fn->annotations = std::move(annotations);
        fn->documentation = documentation;
        fn->documentationSpan = documentationSpan;
        if (documentation.has_value() && !methodShared &&
            !impl->contractName.has_value() &&
            activeDocWarnings) {
            // Same rule as a top-level non-share declaration:
            // the comment would silently never render, so warn.
            // A contract implementation's methods are non-share
            // by construction but render under their type (or
            // contract) when that surface is shared, so a `///`
            // there is documentation, not an orphan.
            Diagnostic warning{
                "doc",
                "Documentation comment on non-share method '" +
                    fn->name +
                    "' will not be included by `claw doc`.",
                documentationSpan};
            warning.severity = DiagnosticSeverity::Warning;
            activeDocWarnings->push_back(std::move(warning));
        }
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
    contract->nameSpan = spanFromToken(previous());
    parseTypeParameterList(&contract->typeParams);

    consume(TokenKind::LBrace, "Expected '{' to start contract body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        // A `///` directly above a contract method documents
        // that method; annotations may sit between the
        // comment and the method, as in `implements`.
        std::optional<std::string> documentation;
        SourceSpan documentationSpan;
        std::vector<Annotation> annotations;
        while (true) {
            if (collectDocumentation(documentation,
                                     documentationSpan)) {
                continue;
            }
            if (check(TokenKind::At)) {
                auto more = parseAnnotations();
                annotations.insert(annotations.end(),
                                   std::make_move_iterator(more.begin()),
                                   std::make_move_iterator(more.end()));
                continue;
            }
            break;
        }
        if (check(TokenKind::RBrace) || isAtEnd()) {
            if (documentation.has_value() && activeDocWarnings) {
                Diagnostic warning{
                    "doc",
                    "Documentation comment has no following "
                    "method declaration.",
                    documentationSpan};
                warning.severity = DiagnosticSeverity::Warning;
                activeDocWarnings->push_back(std::move(warning));
            }
            break;
        }
        if (!match(TokenKind::KwFn)) {
            failAtCurrent("Expected 'fn' inside 'contract' block");
        }
        validateAnnotations(annotations, "method");
        auto fn = parseFnDeclaration(false);
        fn->annotations = std::move(annotations);
        fn->documentation = documentation;
        fn->documentationSpan = documentationSpan;
        if (fn->body) {
            throw DiagnosticError(
                "Parsing failed.",
                std::vector<Diagnostic>{Diagnostic{
                    "parse",
                    "Contract method '" + fn->name +
                        "' cannot have a body: a `contract` declares "
                        "signatures only. Hint: remove the body, or "
                        "move the implementation into an `implements` "
                        "block for a concrete type.",
                    fn->span}});
        }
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
    choice->nameSpan = spanFromToken(previous());
    parseTypeParameterList(&choice->typeParams);

    consume(TokenKind::LBrace, "Expected '{' to start choice body");
    while (!check(TokenKind::RBrace) && !isAtEnd()) {
        // A `///` directly above a variant documents that
        // variant.
        std::optional<std::string> documentation;
        SourceSpan documentationSpan;
        collectDocumentation(documentation, documentationSpan);
        if (check(TokenKind::RBrace) || isAtEnd()) {
            if (documentation.has_value() && activeDocWarnings) {
                Diagnostic warning{
                    "doc",
                    "Documentation comment has no following "
                    "variant declaration.",
                    documentationSpan};
                warning.severity = DiagnosticSeverity::Warning;
                activeDocWarnings->push_back(std::move(warning));
            }
            break;
        }
        ChoiceVariant variant;
        variant.documentation = documentation;
        variant.documentationSpan = documentationSpan;
        if (!matchNameOrKeyword()) {
            failAtCurrent("Expected variant tag");
        }
        variant.span = spanFromToken(previous());
        variant.tag = previous().text;

        if (match(TokenKind::LParen)) {
            if (!check(TokenKind::RParen)) {
                do {
                    // Choice payloads are positional only (ratified design decision,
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

void Parser::rejectQualifiedTypeName(const Token& firstToken,
                                     const std::string& firstName) {
    if (!check(TokenKind::Dot) || pos + 1 >= tokens.size() ||
        !isNameToken(tokens[pos + 1].kind)) {
        return;
    }
    std::string qualified = firstName;
    std::string lastSegment = firstName;
    while (match(TokenKind::Dot)) {
        consumeNameToken("Expected a name after '.' in a qualified name");
        lastSegment = previous().text;
        qualified += "." + lastSegment;
    }
    failAt(firstToken,
           "Qualified type names are not part of Cat: `" + qualified +
               "` cannot be written where a type is expected. Hint: "
               "import the type by name, for example `import ...{ " +
               lastSegment + " }`, then write the bare name `" +
               lastSegment + "`.");
}

std::unique_ptr<TypeNode> Parser::parseType() {
    DepthGuard guard(*this);
    auto type = std::make_unique<TypeNode>();
    const Token startToken = peek();
    type->span = spanFromToken(startToken);

    if (match(TokenKind::KwRaw)) {
        // `raw CStr` / `raw Bytes` / `raw MutBytes`: the only
        // raw-prefixed type spellings, borrowed foreign buffers
        // produced by `as_c_str()` / `as_bytes()` /
        // `as_mut_bytes()`. Sema confines them to `foreign c`
        // parameter positions.
        const Token rawToken = previous();
        const std::optional<std::string> rawName =
            check(TokenKind::Identifier)
                ? canonicalBuiltinTypeName(peek().text)
                : std::nullopt;
        if (!rawName.has_value() ||
            (*rawName != "CStr" && *rawName != "Bytes" &&
             *rawName != "MutBytes")) {
            failAt(rawToken,
                   "`raw` may only prefix `CStr`, `Bytes` or "
                   "`MutBytes` in a type, for example "
                   "`fn write(fd: Int32, buf: raw Bytes) -> Int64` "
                   "inside `foreign c`. Hint: borrowed values are "
                   "written `ref T` / `ref mut T`.");
        }
        advance();
        type->name = *rawName;
        type->isRawForeign = true;
        return type;
    }

    if (match(TokenKind::KwRef)) {
        if (match(TokenKind::KwMut)) {
            type->viewKind = "ref mut";
        } else {
            type->viewKind = "ref";
        }
        if (match(TokenKind::LBracket)) {
            if (type->viewKind == "ref mut") {
                failAt(previous(), "`ref mut[s]` is not supported. Scoped views are written `ref[s]`.");
            }
            consumeNameToken("Expected scope name inside ref[]");
            type->viewScope = previous().text;
            consume(TokenKind::RBracket, "Expected ']' after scope name");
        }
    }

    if (match(TokenKind::KwFn)) {
        // Function type `fn(A, B) -> R` (PRD section 22 point 10);
        // the return type defaults to Unit.
        type->name = "Fn";
        type->isFnType = true;
        consume(TokenKind::LParen, "Expected '(' after `fn` in a function type, for example `fn(Int32) -> Int32`.");
        if (!check(TokenKind::RParen)) {
            do {
                type->params.push_back(parseType());
            } while (match(TokenKind::Comma));
        }
        consume(TokenKind::RParen, "Expected ')' after function type parameters.");
        if (match(TokenKind::Arrow)) {
            type->fnReturnType = parseType();
        } else {
            auto unit = std::make_unique<TypeNode>();
            unit->span = type->span;
            unit->name = "Unit";
            type->fnReturnType = std::move(unit);
        }
        return type;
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
    type->name = canonicalTypeSpelling(previous().text);
    rejectQualifiedTypeName(previous(), type->name);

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
