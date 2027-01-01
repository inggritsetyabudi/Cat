#include "claw_semantic/type_checking/sema/sema_internal.h"

#include <cctype>
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/builtin_type_names.h"

#include <algorithm>
#include <cstddef>
#include <functional>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

void SemanticAnalyzer::registerPrelude() {
    auto registerBuiltin = [&](const std::string& name) {
        FunctionSignature signature;
        signature.paramTypes.push_back(makeUnknownType());
        signature.returnType = makePlainType("Unit");
        signature.isExternal = true;
        signature.isBuiltin = true;

        analysisResult.functionsByName[name] = signature;

        auto sym = std::make_shared<Symbol>();
        sym->name = name;
        sym->kind = SymbolKind::Function;
        sym->isExternal = true;
        sym->isBuiltin = true;
        sym->type = makeUnknownType(name);
        if (!scopes.define(name, sym)) {
            reportError("Duplicate prelude name: " + name, "CAT0105");
        }
    };

    registerBuiltin("print");
    registerBuiltin("println");

    // Confined errno (i67): `errno()` reads the thread's OS
    // error code as a plain Int32, only inside `raw { }`
    // immediately after the failing foreign call. It is a
    // builtin external contract with the linkage name `errno`
    // so the ordinary fences apply unchanged -- outside `raw`
    // is CAT0115, the name cannot be redeclared by a Cat or
    // `foreign c` function (duplicate declaration), and it is
    // only called, never a value. The errno pointer itself
    // never reaches the surface: admission pins the exact
    // `Int32()` signature and the backend lowers the call to
    // a `__errno_location` load, so there is no raw pointer
    // return and no USize laundering spelling.
    {
        FunctionSignature signature;
        signature.returnType = makePlainType("Int32");
        signature.isExternal = true;
        signature.isBuiltin = true;
        signature.externalInfo = ExternalCallableInfo{"", "c", "errno"};
        analysisResult.functionsByName["errno"] = signature;

        auto sym = std::make_shared<Symbol>();
        sym->name = "errno";
        sym->kind = SymbolKind::Function;
        sym->isExternal = true;
        sym->isBuiltin = true;
        sym->type = makeUnknownType("errno");
        if (!scopes.define("errno", sym)) {
            reportError("Duplicate prelude name: errno", "CAT0105");
        }
    }
}

void SemanticAnalyzer::analyze(ModuleDecl* module) {
    currentModuleName = module && !module->name.empty() ? module->name : "<unknown>";
    analysisResult = AnalysisResult{};
    diagnostics.clear();
    compatReportedUses.clear();
    compatSuppressionDepth = 0;
    compatSuppressedTypeName.clear();
    currentFunction = nullptr;
    currentSignature = nullptr;
    implicitTailExpr = nullptr;
    currentViewReturnSources = ViewSourceExpr{};
    currentViewReturnSeen = false;
    currentViewReturnNode = nullptr;
    viewReturnEquations.clear();
    loopDepth = 0;
    rawDepth = 0;
    activeNamedScopes.clear();
    lexicalScopeDepth = 0;
    namedBorrowScopes.clear();

    // Inject built-in choices if not already declared by the user
    bool hasMaybe = false;
    bool hasResult = false;
    bool hasArenaError = false;
    bool hasCStrError = false;
    for (const auto& decl : module->declarations) {
        if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (choice->name == "Maybe") hasMaybe = true;
            if (choice->name == "Result") hasResult = true;
            if (choice->name == "ArenaError") hasArenaError = true;
            if (choice->name == "CStrError") hasCStrError = true;
        }
    }

    if (!hasMaybe) {
        auto maybeChoice = std::make_unique<ChoiceDecl>();
        maybeChoice->name = "Maybe";
        maybeChoice->typeParams = {"T"};
        ChoiceVariant noneVar;
        noneVar.tag = "None";
        ChoiceVariant someVar;
        someVar.tag = "Some";
        FnParam somePayload;
        somePayload.name = "value";
        somePayload.type = std::make_unique<TypeNode>();
        somePayload.type->name = "T";
        someVar.payloads.push_back(std::move(somePayload));
        maybeChoice->variants.push_back(std::move(noneVar));
        maybeChoice->variants.push_back(std::move(someVar));
        module->declarations.insert(module->declarations.begin(), std::move(maybeChoice));
    }

    if (!hasResult) {
        auto resultChoice = std::make_unique<ChoiceDecl>();
        resultChoice->name = "Result";
        resultChoice->typeParams = {"T", "E"};
        ChoiceVariant okVar;
        okVar.tag = "Ok";
        FnParam okPayload;
        okPayload.name = "value";
        okPayload.type = std::make_unique<TypeNode>();
        okPayload.type->name = "T";
        okVar.payloads.push_back(std::move(okPayload));
        ChoiceVariant failVar;
        failVar.tag = "Fail";
        FnParam failPayload;
        failPayload.name = "cause";
        failPayload.type = std::make_unique<TypeNode>();
        failPayload.type->name = "E";
        failVar.payloads.push_back(std::move(failPayload));
        resultChoice->variants.push_back(std::move(okVar));
        resultChoice->variants.push_back(std::move(failVar));
        module->declarations.insert(module->declarations.begin(), std::move(resultChoice));
    }

    if (!hasArenaError) {
        // ArenaError is an ordinary payload-less choice on the
        // surface: `pick error { StaleId { ... } ForeignId { ... }
        // OutOfBounds { ... } }` is the one way to discriminate why
        // try_get/try_get_mut failed (spec/memory_model/arena.md).
        auto arenaErrorChoice = std::make_unique<ChoiceDecl>();
        arenaErrorChoice->name = "ArenaError";
        for (const char* tag : {"StaleId", "ForeignId", "OutOfBounds"}) {
            ChoiceVariant variant;
            variant.tag = tag;
            arenaErrorChoice->variants.push_back(std::move(variant));
        }
        module->declarations.insert(
            module->declarations.begin(), std::move(arenaErrorChoice));
    }

    if (!hasCStrError) {
        // CStrError is the payload-less failure choice of
        // `Str.as_c_str()` / `String.as_c_str()` (ratified design decision,
        // 2026-12-26): `pick text.as_c_str() { Ok(c) { ... }
        // Fail(error) { ... } }` discriminates InteriorNul (a NUL
        // byte inside the text) from NotTerminated (a Str view
        // whose following byte is not the terminator).
        auto cStrErrorChoice = std::make_unique<ChoiceDecl>();
        cStrErrorChoice->name = "CStrError";
        for (const char* tag : {"InteriorNul", "NotTerminated"}) {
            ChoiceVariant variant;
            variant.tag = tag;
            cStrErrorChoice->variants.push_back(std::move(variant));
        }
        module->declarations.insert(
            module->declarations.begin(), std::move(cStrErrorChoice));
    }

    validateNameCasing(module);

    localCompatTypes.clear();
    for (const auto& decl : module->declarations) {
        if (const auto* shape =
                dynamic_cast<const ShapeDecl*>(decl.get())) {
            localCompatTypes[shape->name] = shape->compatMetadata();
        } else if (const auto* choice =
                       dynamic_cast<const ChoiceDecl*>(decl.get())) {
            localCompatTypes[choice->name] = choice->compatMetadata();
        }
    }

    enterSemanticScope();
    registerPrelude();
    registerBuiltinContracts();
    registerImports(module);
    declareTopLevel(module);
    resolveTopLevelTypes(module);
    validateNamedLayouts(module);
    checkDropWholeReplacement(module);

    for (auto& decl : module->declarations) {
        analyzeDecl(decl.get());
    }

    // Every local body is analyzed: narrow each carrier
    // return summary from the conservative every-input set
    // to the exact proven may-set of its return equation.
    refineViewReturnSummaries();
    // Narrow each recorded call's return may-set at its
    // instantiation (the resolved implementation's subset),
    // then settle the deferred temporary-borrow verdicts
    // against those exact sets.
    specializeCallReturnSources();
    recheckPendingTemporaryBorrows();

    exitSemanticScope();

    // Preserve symbolic literal types while contexts are inferred. Only after all
    // declarations have been analyzed may uncontextualized floats default to
    // Float64. Finalize every analyzed float leaf, including unary operands,
    // discarded values and inferred aggregate/carrier payloads, before lowering.
    if (diagnostics.empty()) {
        std::vector<const FloatExpr*> floatLiterals;
        for (auto& [expr, type] : analysisResult.exprTypes) {
            if (isFloatLiteralType(type)) {
                type = defaultFloatLiteralType();
            }
            if (const auto* literal = dynamic_cast<const FloatExpr*>(expr)) {
                floatLiterals.push_back(literal);
            }
        }
        std::sort(floatLiterals.begin(), floatLiterals.end(), [](const FloatExpr* a, const FloatExpr* b) {
            if (a->span.line != b->span.line) return a->span.line < b->span.line;
            return a->span.column < b->span.column;
        });
        for (const auto* expr : floatLiterals) {
            const auto& type = analysisResult.exprTypes.at(expr);
            const auto literal = splitNumericLiteralText(expr->value);
            if (isFloatTypeName(type.name) && !floatLiteralFitsTarget(literal.magnitude, type.name)) {
                reportError(expr, "Float literal '" + literal.magnitude + "' does not fit target type " + type.name + ".", "CAT0107");
            }
        }
    }

    if (!diagnostics.empty()) {
        throw DiagnosticError(
            "Semantic analysis failed with " + std::to_string(diagnostics.size()) + " errors.",
            diagnostics);
    }
}

void SemanticAnalyzer::validateNameCasing(const ModuleDecl* module) {
    const auto requireCase = [this](
                                const std::string& name,
                                const SourceSpan& span,
                                bool requireUppercase,
                                std::string_view category,
                                bool allowDiscard = false) {
        if (name == "true" || name == "false") {
            // `true`/`false` are Bool literals, not names: a binding
            // with that name could never be referred to, because every
            // use parses as the literal.
            reportError(
                span,
                "'" + name + "' is a Bool literal and cannot be used as a name. "
                "Choose a different name, for example 'is_" + name + "'.", "CAT0111");
            return;
        }
        if (allowDiscard && name == "_") {
            return;
        }
        if ((name == "vec" || name == "set" || name == "map") &&
            (category == "Variable name" || category == "Parameter name" ||
             category == "Function name")) {
            // PRD section 2: vec/set/map are reserved collection
            // literal words, so `vec[`, `set(`, and `map{` always read
            // as literals. A binding, parameter, or function with one
            // of those names could be declared but never used in
            // those positions; reject the declaration by name instead
            // of misdiagnosing the use site. Field names stay allowed:
            // `owner.map` is unambiguous.
            reportError(
                span,
                "'" + name + "' is a reserved collection literal word and cannot be used as a " +
                    std::string(category == "Function name" ? "function" :
                                category == "Parameter name" ? "parameter" : "variable") +
                    " name. Choose a different name, for example '" + name + "_values'.", "CAT0111");
            return;
        }

        if (requireUppercase) {
            if (const auto builtin = canonicalBuiltinTypeName(name);
                builtin && *builtin != name) {
                // Builtin names are case-insensitive (ratified design decision,
                // 2026-12-23), so a user type spelled like one in
                // any non-canonical casing (ID, STRING, SHOW) would be the same
                // name as the builtin; reject the declaration by
                // name instead of silently folding it.
                reportError(
                    span,
                    std::string(category) + " '" + name +
                        "' is a built-in type name (builtin names ignore "
                        "capitalization, so it is the same name as '" +
                        *builtin + "'). Choose a different name, for example '" +
                        name + "Value'.", "CAT0111");
                return;
            }
        }
        const bool valid = requireUppercase ? startsWithUppercase(name) : startsWithLowercase(name);
        if (!valid && !name.empty()) {
            // An underscore-prefixed name (`_other`, the Rust
            // unused-marker habit) is not legal Cat: the only
            // discard spelling is exactly `_`, where a discard
            // is allowed at all. Tutor that, plus the plain
            // name for a value that is actually used -- never
            // suggest the rejected spelling back.
            std::string stripped = name;
            while (!stripped.empty() && stripped.front() == '_') {
                stripped.erase(stripped.begin());
            }
            std::string renamed = stripped.empty() ? name : stripped;
            renamed.front() = requireUppercase
                ? static_cast<char>(std::toupper(static_cast<unsigned char>(renamed.front())))
                : static_cast<char>(std::tolower(static_cast<unsigned char>(renamed.front())));
            std::string hint;
            if (stripped.empty() && allowDiscard) {
                hint = "Hint: the discard spelling is exactly '_'; ";
            } else if (stripped.size() != name.size() && !stripped.empty() &&
                       !requireUppercase) {
                hint = "Hint: rename it to '" + renamed +
                    "' if the value is used";
                if (allowDiscard) {
                    hint += ", or to exactly '_' if it is intentionally "
                            "unused (underscore-prefixed names are not "
                            "legal Cat)";
                }
                hint += "; ";
            } else {
                hint = "Hint: rename it to '" + renamed +
                    "' (and update its uses); ";
            }
            reportError(
                span,
                std::string(category) + " '" + name + "' must start with " +
                    (requireUppercase ? "an uppercase" : "a lowercase") +
                    " letter. " + hint +
                    (requireUppercase
                         ? "type names are PascalCase, so a type is never "
                           "confused with a value."
                         : "value and function names are snake_case, so a "
                           "value is never confused with a type."), "CAT0111");
        }
    };

    const auto requireTypeParameters = [&](const std::vector<std::string>& names, const SourceSpan& span) {
        std::unordered_set<std::string> seen;
        for (const auto& name : names) {
            if (!seen.insert(name).second) {
                reportError(span, "Duplicate type parameter '" + name + "'. Hint: each type parameter needs its own name, for example [T, U].", "CAT0105");
                continue;
            }
            if (typeCatalog.isBuiltinTypeName(name)) {
                reportError(
                    span,
                    "'" + name + "' is a built-in type name and cannot be used as a type "
                    "parameter. Choose a different parameter name, for example 'T'.", "CAT0111");
                continue;
            }
            requireCase(name, span, true, "Type parameter");
        }
    };

    std::function<void(const Expr*)> requireExpr;
    std::function<void(const PickPattern*)> requireTuplePattern;
    std::function<void(const BlockStmt*)> requireBlock;
    requireTuplePattern = [&](const PickPattern* pattern) {
        if (!pattern) {
            return;
        }
        if (pattern->kind == PickPatternKind::Binding) {
            // A capitalized bare name is a variant tag, not a binding;
            // semantic pattern validation reports it when it is not a
            // variant of the expected choice type.
            if (!pattern->name.empty() && pattern->name.front() >= 'A' &&
                pattern->name.front() <= 'Z') {
                return;
            }
            requireCase(pattern->name, pattern->span, false, "Variable name", true);
            return;
        }
        for (const auto& element : pattern->elements) {
            requireTuplePattern(element.get());
        }
    };
    requireBlock = [&](const BlockStmt* block) {
        if (!block) {
            return;
        }

        for (const auto& stmt : block->statements) {
            if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt.get())) {
                if (!binding->tuplePattern) {
                    requireCase(binding->name, spanOr(binding->nameSpan, binding->span), false, "Variable name", true);
                } else {
                    requireTuplePattern(binding->tuplePattern.get());
                }
                requireExpr(binding->value.get());
            } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(stmt.get())) {
                requireCase(tryStmt->name, spanOr(tryStmt->nameSpan, tryStmt->span), false, "Variable name", true);
                if (!tryStmt->failName.empty()) {
                    requireCase(tryStmt->failName, spanOr(tryStmt->failNameSpan, tryStmt->span), false, "Variable name", true);
                }
                requireExpr(tryStmt->expr.get());
                requireBlock(tryStmt->failBlock.get());
            } else if (const auto* ifStmt = dynamic_cast<const IfStmt*>(stmt.get())) {
                requireExpr(ifStmt->condition.get());
                requireBlock(ifStmt->thenBlock.get());
                requireBlock(ifStmt->elseBlock.get());
            } else if (const auto* loop = dynamic_cast<const LoopStmt*>(stmt.get())) {
                requireExpr(loop->condition.get());
                requireBlock(loop->body.get());
            } else if (const auto* scan = dynamic_cast<const ScanStmt*>(stmt.get())) {
                requireCase(scan->itemName, spanOr(scan->itemSpan, scan->span), false, "Variable name", true);
                if (!scan->indexName.empty()) {
                    requireCase(scan->indexName, spanOr(scan->indexSpan, scan->span), false, "Variable name", true);
                }
                requireExpr(scan->iterable.get());
                requireBlock(scan->body.get());
            } else if (const auto* scope = dynamic_cast<const ScopeStmt*>(stmt.get())) {
                requireCase(scope->name, spanOr(scope->nameSpan, scope->span), false, "Scope name");
                requireBlock(scope->body.get());
            } else if (const auto* pick = dynamic_cast<const PickStmt*>(stmt.get())) {
                requireExpr(pick->value.get());
                for (const auto& branch : pick->branches) {
                    requireTuplePattern(branch.pattern.get());
                    requireBlock(branch.body.get());
                }
            } else if (const auto* raw = dynamic_cast<const RawStmt*>(stmt.get())) {
                requireBlock(raw->body.get());
            } else if (const auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt.get())) {
                requireExpr(exprStmt->expr.get());
            } else if (const auto* ret = dynamic_cast<const ReturnStmt*>(stmt.get())) {
                requireExpr(ret->value.get());
            } else if (const auto* assign = dynamic_cast<const AssignStmt*>(stmt.get())) {
                requireExpr(assign->target.get());
                requireExpr(assign->value.get());
            }
        }
    };
    requireExpr = [&](const Expr* expr) {
        if (!expr) {
            return;
        }
        if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
            requireExpr(binary->left.get());
            requireExpr(binary->right.get());
        } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
            requireExpr(unary->operand.get());
        } else if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            requireExpr(call->callee.get());
            for (const auto& arg : call->args) requireExpr(arg.get());
        } else if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            requireExpr(member->object.get());
        } else if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
            requireExpr(index->object.get());
            requireExpr(index->index.get());
        } else if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
            requireExpr(borrow->target.get());
        } else if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
            for (const auto& field : shape->fields) requireExpr(field.value.get());
        } else if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            requireExpr(ifExpr->condition.get());
            requireBlock(ifExpr->thenBlock.get());
            requireBlock(ifExpr->elseBlock.get());
        } else if (const auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
            requireExpr(pickExpr->value.get());
            for (const auto& branch : pickExpr->branches) {
                requireTuplePattern(branch.pattern.get());
                requireBlock(branch.body.get());
            }
        }
    };

    const auto requireFunction = [&](const FnDecl* fn) {
        if (!fn) {
            return;
        }
        requireCase(fn->name, spanOr(fn->nameSpan, fn->span), false, "Function name");
        for (const auto& param : fn->params) {
            requireCase(param.name, param.span, false, "Parameter name", true);
        }
        requireBlock(fn->body.get());
    };

    for (const auto& decl : module->declarations) {
        if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            requireCase(shape->name, spanOr(shape->nameSpan, shape->span), true, "Type name");
            requireTypeParameters(shape->typeParams, shape->span);
            if (shape->isViewShape) {
                requireCase(shape->scopeParamName, shape->span, false, "Scope name");
            }
            for (const auto& field : shape->fields) {
                requireCase(field.name, field.span, false, "Field name");
            }
        } else if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            requireCase(choice->name, spanOr(choice->nameSpan, choice->span), true, "Type name");
            requireTypeParameters(choice->typeParams, choice->span);
            for (const auto& variant : choice->variants) {
                if (variant.tag == "true" || variant.tag == "false") {
                    reportError(
                        variant.span,
                        "'" + variant.tag + "' is a Bool literal and cannot be used as a name. "
                        "Choose a different variant name, for example 'is_" + variant.tag + "'.", "CAT0111");
                }
            }
        } else if (const auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
            requireCase(contract->name, spanOr(contract->nameSpan, contract->span), true, "Type name");
            requireTypeParameters(contract->typeParams, contract->span);
            for (const auto& method : contract->methods) {
                requireFunction(method.get());
            }
        } else if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            requireTypeParameters(fn->typeParams, fn->span);
            for (const auto& bound : fn->bounds) {
                requireCase(bound.contract, bound.span, true, "Type name");
            }
            requireFunction(fn);
        } else if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
            requireCase(stat->name, spanOr(stat->nameSpan, stat->span), false, "Variable name");
        } else if (const auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get())) {
            requireCase(impl->typeName, impl->span, true, "Type name");
            if (impl->contractName.has_value()) {
                requireCase(*impl->contractName, impl->span, true, "Type name");
            }
            // Target brackets may name concrete types
            // (`implements Box[Int32] ...`); only the names that are
            // not builtin types are type-parameter candidates here.
            {
                std::vector<std::string> candidates;
                for (const auto& name : impl->typeParams) {
                    if (!typeCatalog.isBuiltinTypeName(name)) {
                        candidates.push_back(name);
                    }
                }
                requireTypeParameters(candidates, impl->span);
            }
            for (const auto& bound : impl->bounds) {
                requireCase(bound.contract, bound.span, true, "Type name");
            }
            for (const auto& method : impl->methods) {
                requireFunction(method.get());
            }
        }
    }
}

void SemanticAnalyzer::registerImports(const ModuleDecl* module) {
    auto defineModule = [&](const std::string& name, std::shared_ptr<ModuleInfo> moduleInfo = {},
                            SourceSpan span = {}) {
        auto sym = std::make_shared<Symbol>();
        sym->name = name;
        sym->kind = SymbolKind::Module;
        sym->isExternal = true;
        sym->type = makeUnknownType(name);
        sym->moduleInfo = std::move(moduleInfo);
        if (!scopes.define(name, sym)) {
            reportError(span,
                        "Duplicate imported name: " + name +
                            ". Hint: import one of them under a different alias, for example `import src.math as left_math`, or remove the duplicate import.", "CAT0105");
        }
    };

    auto defineFunction = [&](const ImportedBinding& binding) {
        if (binding.functionSignature.has_value()) {
            FunctionSignature signature = *binding.functionSignature;
            signature.isExternal = true;
            analysisResult.functionsByName[binding.name] = signature;
        }

        auto sym = std::make_shared<Symbol>();
        sym->name = binding.name;
        sym->kind = SymbolKind::Function;
        sym->isExternal = true;
        sym->type = makeUnknownType(binding.name);
        if (!scopes.define(binding.name, sym)) {
            reportError(binding.span,
                        "Duplicate imported name: " + binding.name +
                            ". Hint: import one of them under a different alias, for example `import ...{ " +
                            binding.name + " as other_" + binding.name +
                            " }`, or remove the duplicate import.", "CAT0105");
        }
    };

    auto defineType = [&](const ImportedBinding& binding) {
        if (binding.kind == SymbolKind::Choice) {
            typeCatalog.registerChoiceName(
                binding.name,
                binding.choiceInfo.has_value()
                    ? std::optional<size_t>(binding.choiceInfo->typeParams.size())
                    : std::nullopt);
            if (binding.choiceInfo.has_value()) {
                analysisResult.choicesByName[binding.name] = *binding.choiceInfo;
                if (!binding.nominalIdentity.empty()) {
                    analysisResult.choicesByIdentity[binding.nominalIdentity] =
                        *binding.choiceInfo;
                }
            }
        } else {
            if (binding.shapeInfo.has_value() && binding.shapeInfo->isViewShape) {
                typeCatalog.registerViewShapeName(binding.name, binding.shapeInfo->scopeParamName);
            } else {
                typeCatalog.registerShapeName(
                    binding.name,
                    binding.shapeInfo.has_value()
                        ? std::optional<size_t>(binding.shapeInfo->typeParams.size())
                        : std::nullopt);
            }
            if (binding.shapeInfo.has_value()) {
                ShapeInfo imported = *binding.shapeInfo;
                imported.isForeign = true;
                analysisResult.shapesByName[binding.name] = imported;
                if (!binding.nominalIdentity.empty()) {
                    analysisResult.shapesByIdentity[binding.nominalIdentity] =
                        imported;
                }
            }
        }
        typeCatalog.registerNominalIdentity(binding.name, binding.nominalIdentity);

        // Methods exported with the shape register under the
        // imported (possibly aliased) name, so `Point.new(...)`
        // and `point.sum()` resolve exactly like a local method;
        // the signature identity keeps the defining module, so
        // linkage still targets the defining declaration.
        for (const auto& [methodName, methodSignature] : binding.exportedMethods) {
            FunctionSignature signature = methodSignature;
            signature.isExternal = true;
            if (signature.receiverType.has_value()) {
                signature.receiverType->name = binding.name;
            }
            analysisResult.functionsByName[binding.name + "." + methodName] =
                std::move(signature);
        }

        auto sym = std::make_shared<Symbol>();
        sym->name = binding.name;
        sym->kind = binding.kind;
        sym->isExternal = true;
        sym->type = makeOwnedType(binding.name);
        if (!scopes.define(binding.name, sym)) {
            reportError(binding.span,
                        "Duplicate imported name: " + binding.name +
                            ". Hint: import one of them under a different alias, for example `import ...{ " +
                            binding.name + " as Other" + binding.name +
                            " }`, or remove the duplicate import.", "CAT0105");
        }
    };

    auto defineContract = [&](const ImportedBinding& binding) {
        // An imported `share contract` registers under its import
        // name/alias, but keeps its defining-module identity, so
        // bounds and implementations match the contract itself.
        // It is deliberately not a local contract: importing does
        // not make this module the contract's module for the
        // orphan rule.
        if (isBuiltinContractName(binding.name)) {
            reportError("Duplicate imported name: " + binding.name +
                        " is a builtin stdlib contract and cannot be "
                        "shadowed by an import. Hint: import it under "
                        "a different alias.", "CAT0105");
        } else if (binding.contractInfo.has_value()) {
            analysisResult.contractsByName[binding.name] =
                *binding.contractInfo;
            for (const auto& [methodName, methodSignature] :
                 binding.contractInfo->methods) {
                analysisResult.contractMethods[binding.name + "." +
                                               methodName] = methodSignature;
            }
        }
        auto sym = std::make_shared<Symbol>();
        sym->name = binding.name;
        sym->kind = SymbolKind::Contract;
        sym->isExternal = true;
        sym->type = makePlainType(binding.name);
        if (!scopes.define(binding.name, sym)) {
            reportError(binding.span,
                        "Duplicate imported name: " + binding.name +
                            ". Hint: import one of them under a different alias, for example `import ...{ " +
                            binding.name + " as Other" + binding.name +
                            " }`, or remove the duplicate import.", "CAT0105");
        }
    };

    if (!importedBindings.empty()) {
        // Transitive shape/choice declarations register
        // identity-only: a maker-returned shape the
        // importer never imported by name stays
        // unnameable there, but its fields are known,
        // so a closure inside it is seen exactly as
        // when the type is imported by name. A module
        // import carries every shared declaration the
        // same way.
        for (const auto& binding : importedBindings) {
            for (const auto& [identity, info] :
                 binding.transitiveShapes) {
                ShapeInfo imported = info;
                imported.isForeign = true;
                imported.isTransitiveOnly = true;
                analysisResult.shapesByIdentity.try_emplace(
                    identity, std::move(imported));
            }
            for (const auto& [identity, info] :
                 binding.transitiveChoices) {
                ChoiceInfo imported = info;
                imported.isTransitiveOnly = true;
                analysisResult.choicesByIdentity.try_emplace(
                    identity, std::move(imported));
            }
            if (binding.moduleInfo) {
                for (const auto& [name, item] :
                     binding.moduleInfo->exportedItems) {
                    (void)name;
                    if (item.nominalIdentity.empty()) {
                        continue;
                    }
                    if (item.shapeInfo.has_value()) {
                        ShapeInfo imported = *item.shapeInfo;
                        imported.isForeign = true;
                        imported.isTransitiveOnly = true;
                        analysisResult.shapesByIdentity
                            .try_emplace(item.nominalIdentity,
                                         std::move(imported));
                    }
                    if (item.choiceInfo.has_value()) {
                        ChoiceInfo imported = *item.choiceInfo;
                        imported.isTransitiveOnly = true;
                        analysisResult.choicesByIdentity
                            .try_emplace(item.nominalIdentity,
                                         std::move(imported));
                    }
                }
            }
        }
        for (const auto& binding : importedBindings) {
            switch (binding.kind) {
                case SymbolKind::Module:
                    defineModule(binding.name, binding.moduleInfo, binding.span);
                    break;
                case SymbolKind::Function:
                    defineFunction(binding);
                    break;
                case SymbolKind::Choice:
                case SymbolKind::Shape:
                    defineType(binding);
                    break;
                case SymbolKind::Contract:
                    defineContract(binding);
                    break;
                default:
                    defineModule(binding.name, binding.moduleInfo, binding.span);
                    break;
            }
        }
        // Manual contract implementations exported with a shared
        // shape/choice or a shared contract register after every
        // binding is known, so a method lands under the name this
        // module imported the target type by. The same
        // implementation reachable through both its shape and its
        // contract registers once (identity dedupe); two distinct
        // implementations for one (type, contract) pair overlap.
        for (const auto& binding : importedBindings) {
            for (const auto& exported : binding.exportedContractImpls) {
                std::string targetName = exported.impl.targetName;
                if (binding.kind == SymbolKind::Shape ||
                    binding.kind == SymbolKind::Choice) {
                    targetName = binding.name;
                } else if (!exported.impl.targetIdentity.empty()) {
                    for (const auto& other : importedBindings) {
                        if ((other.kind == SymbolKind::Shape ||
                             other.kind == SymbolKind::Choice) &&
                            other.nominalIdentity ==
                                exported.impl.targetIdentity) {
                            targetName = other.name;
                            break;
                        }
                    }
                }
                registerContractImpl(exported.impl, nullptr);
                for (const auto& [methodName, methodSignature] :
                     exported.methods) {
                    const std::string key = targetName + "." + methodName;
                    const auto existing =
                        analysisResult.functionsByName.find(key);
                    if (existing != analysisResult.functionsByName.end() &&
                        existing->second.identity !=
                            methodSignature.identity) {
                        continue; // overlap already reported above
                    }
                    FunctionSignature signature = methodSignature;
                    signature.isExternal = true;
                    if (signature.receiverType.has_value()) {
                        signature.receiverType->name = targetName;
                    }
                    analysisResult.functionsByName[key] =
                        std::move(signature);
                }
                if (!exported.impl.contractName.empty()) {
                    auto& contracts =
                        analysisResult.shapeContracts[targetName];
                    if (std::find(contracts.begin(), contracts.end(),
                                  exported.impl.contractName) ==
                        contracts.end()) {
                        contracts.push_back(exported.impl.contractName);
                    }
                }
            }
        }
        return;
    }

    auto registerImportedName = [&](const std::string& name) {
        if (startsWithUppercase(name)) {
            typeCatalog.registerShapeName(name);
        } else {
            defineModule(name);
        }
    };

    for (const auto& imp : module->imports) {
        if (!imp.items.empty()) {
            for (const auto& item : imp.items) {
                registerImportedName(item.alias.empty() ? item.name : item.alias);
            }
            continue;
        }

        std::string importedName = imp.modulePath;
        const auto dotPos = importedName.rfind('.');
        if (dotPos != std::string::npos) {
            importedName = importedName.substr(dotPos + 1);
        }
        registerImportedName(importedName);
    }
}

} // namespace claw::frontend
