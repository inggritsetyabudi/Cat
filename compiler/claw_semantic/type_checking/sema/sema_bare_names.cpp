#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <functional>

// Bare names as values: a type, contract, module, or function
// name names a declaration, not a stored value. Simple means
// one spelling per meaning, so each of these is rejected where
// a value is read, with a tutor hint naming the one legal
// spelling (a case where the expected type is known, a literal,
// an associated call, a method on a value, a closure). Before
// this seal a choice or contract name typed as an unknown value
// and only failed in the native backend, and a named function
// read as a value did the same.

namespace claw::frontend {

using namespace sema_detail;

namespace {

std::string joinNames(const std::vector<std::string>& names) {
    std::string text;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i != 0) {
            text += ", ";
        }
        text += "`" + names[i] + "`";
    }
    return text;
}

// `Packet[T]` spelled with concrete example arguments so the
// hint can show a typed binding: `Packet[Int32]`, and for the
// builtin two-parameter choice `Result[Int32, String]`.
std::string spelledChoiceType(const std::string& name,
                              const ChoiceInfo* info) {
    if (!info || info->typeParams.empty()) {
        return name;
    }
    std::string text = name + "[";
    for (size_t i = 0; i < info->typeParams.size(); ++i) {
        if (i != 0) {
            text += ", ";
        }
        text += (name == "Result" && i == 1) ? "String" : "Int32";
    }
    return text + "]";
}

// The case a hint should construct: the first payload-less case
// when one exists (`on`, `None`, `empty`), otherwise the first
// case with its payload spelled as a call (`data(...)`).
std::string exampleCase(const ChoiceInfo* info) {
    if (!info || info->variantOrder.empty()) {
        return "a case";
    }
    for (const auto& variant : info->variantOrder) {
        const auto it = info->variants.find(variant);
        if (it != info->variants.end() && it->second.payloadTypes.empty()) {
            return variant;
        }
    }
    return info->variantOrder.front() + "(...)";
}

std::string choiceValueHint(const std::string& spelled,
                            const ChoiceInfo* info) {
    std::string hint = "Hint: construct a case where the expected "
                       "type is known, for example `val value: " +
                       spelled + " = " + exampleCase(info) +
                       "`, or pass the case where a `" + spelled +
                       "` is expected";
    if (info && !info->variantOrder.empty()) {
        hint += "; the cases are " + joinNames(info->variantOrder);
    }
    return hint + ".";
}

std::string builtinTypeHint(const std::string& name) {
    if (name == "String") {
        return "Hint: construct one with `\"...\".to_string()`, or "
               "use `String` only as a type.";
    }
    if (name == "Str") {
        return "Hint: a string literal is a `Str` value, or use "
               "`Str` only as a type.";
    }
    if (name == "Vec") {
        return "Hint: construct one with the `vec[...]` literal, "
               "or use `Vec[T]` only as a type.";
    }
    if (name == "Span") {
        return "Hint: make one from a collection with "
               "`values.span(start, end)`, or use `Span[T]` only "
               "as a type.";
    }
    if (name == "Array") {
        return "Hint: construct one with an array literal where "
               "the expected type is known, for example "
               "`val values: Array[Int32, 3] = [1, 2, 3]`.";
    }
    if (name == "Anchor") {
        return "Hint: construct one with `Anchor.new(value)`, or "
               "use `Anchor[T]` only as a type.";
    }
    if (name == "Unit") {
        return "Hint: the unit value is written `()`, or use "
               "`Unit` only as a type.";
    }
    if (name == "Fn") {
        return "Hint: a function value type is written "
               "`fn(A) -> R`; `Fn` is not a type you can write.";
    }
    if (name == "Tuple") {
        return "Hint: a tuple type is written `(A, B)` and a "
               "tuple value `(a, b)`.";
    }
    return "Hint: write a value of the type where it is "
           "expected, or use `" +
           name + "` only as a type.";
}

std::string spellTypeNode(const TypeNode& node) {
    if (node.isFnType) {
        std::string text = node.viewKind.empty() ? "fn(" : node.viewKind + " fn(";
        for (size_t i = 0; i < node.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += spellTypeNode(*node.params[i]);
        }
        text += ") -> ";
        text += node.fnReturnType ? spellTypeNode(*node.fnReturnType) : "Unit";
        return text;
    }
    if (node.isTuple) {
        std::string text = "(";
        for (size_t i = 0; i < node.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += spellTypeNode(*node.params[i]);
        }
        return text + ")";
    }
    std::string text = node.name;
    if (!node.params.empty()) {
        text += "[";
        for (size_t i = 0; i < node.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += spellTypeNode(*node.params[i]);
        }
        text += "]";
    }
    return text;
}

} // namespace

bool SemanticAnalyzer::rejectBareNameValue(
    IdentExpr* ident, const std::shared_ptr<Symbol>& sym,
    ResolvedType& type) {
    const std::string& name = ident->name;
    if (!sym) {
        if (isBuiltinContractName(name)) {
            reportError(
                ident,
                "`" + name + "` is a builtin contract, not a value. " +
                    (name == "Show"
                         ? "Hint: use it as a bound (`with T: Show`), "
                           "derive it with `@derive(Show)`, or call "
                           "`show()` on a value."
                     : name == "Default"
                         ? "Hint: use it as a bound (`with T: "
                           "Default`), derive it with "
                           "`@derive(Default)`, or call "
                           "`Type.default()` on the type."
                         : "Hint: use it only as a bound, for "
                           "example `with T: " +
                               name + "`."), "CAT0116");
            type = makeUnknownType(name);
            return true;
        }
        if (typeCatalog.isBuiltinTypeName(name)) {
            reportError(ident, "`" + name +
                                   "` is a builtin type, not a "
                                   "value. " +
                                   builtinTypeHint(name), "CAT0116");
            type = makeUnknownType(name);
            return true;
        }
        return false;
    }

    switch (sym->kind) {
    case SymbolKind::Variable:
        return false;
    case SymbolKind::Choice: {
        const ChoiceInfo* info = lookupChoice(name);
        reportError(ident, "`" + name +
                               "` is a choice type, not a value. " +
                               choiceValueHint(
                                   spelledChoiceType(name, info), info), "CAT0116");
        break;
    }
    case SymbolKind::Contract: {
        std::string method = "method";
        const auto it = analysisResult.contractsByName.find(name);
        if (it != analysisResult.contractsByName.end() &&
            !it->second.methodOrder.empty()) {
            method = it->second.methodOrder.front();
        }
        reportError(
            ident,
            "`" + name +
                "` is a contract, not a value. Hint: use it as a "
                "bound, for example `with T: " +
                name + "`, or call `" + method +
                "(...)` on a value whose type implements `" + name +
                "`.", "CAT0116");
        break;
    }
    case SymbolKind::Shape: {
        const ShapeInfo* info = lookupShape(name);
        if (info && info->isViewShape) {
            reportError(
                ident,
                "`" + name +
                    "` is a view shape type, not a value. Hint: "
                    "construct it inside its scope, for example "
                    "`scope s { val view = " +
                    name + "[s] { ... } }`.", "CAT0116");
        } else if (info && !info->typeParams.empty()) {
            std::string spelled = name + "[";
            for (size_t i = 0; i < info->typeParams.size(); ++i) {
                if (i != 0) {
                    spelled += ", ";
                }
                spelled += "Int32";
            }
            spelled += "]";
            reportError(
                ident,
                "`" + name +
                    "` is a shape type, not a value. Hint: "
                    "construct it with a literal where the expected "
                    "type is known, for example `val value: " +
                    spelled + " = " + name + " { ... }`.", "CAT0116");
        } else {
            reportError(ident, "'" + name +
                                   "' is a shape type, not a value. "
                                   "Hint: construct it with `" +
                                   name + " { ... }`.", "CAT0116");
        }
        break;
    }
    case SymbolKind::Module: {
        std::string example = name + ".function(...)";
        if (sym->moduleInfo) {
            std::vector<std::string> functions;
            for (const auto& [member, binding] :
                 sym->moduleInfo->exportedItems) {
                if (binding.kind == SymbolKind::Function) {
                    functions.push_back(member);
                }
            }
            std::sort(functions.begin(), functions.end());
            if (!functions.empty()) {
                example = name + "." + functions.front() + "(...)";
            }
        }
        reportError(
            ident,
            "`" + name +
                "` is a module, not a value. Hint: call a shared "
                "function through it, for example `" +
                example +
                "`, or import a shared type by name, for example "
                "`import ...{ TypeName }`.", "CAT0116");
        break;
    }
    case SymbolKind::Function:
        reportError(
            ident,
            "`" + name +
                "` is a function, not a value: a named `fn` is "
                "only called, for example `" +
                name +
                "(...)`. Hint: to pass behavior as a value, write "
                "a closure `|x| " +
                name + "(x)` with a `fn(A) -> R` type.", "CAT0116");
        break;
    }
    type = makeUnknownType(name);
    return true;
}

// A bare case name (`green`, `some(1)`, `None`) where no
// expected choice type is known: the name is a declared case,
// not an undefined variable, so name the choice(s) declaring
// it and tutor the one legal spelling -- annotate the binding
// with the choice, or pass the case where that choice is
// expected. A case-only miss (`none` for `None`) names the
// exact spelling. Returns false when no visible choice
// declares a case of this name, leaving the ordinary
// undefined-variable diagnostic in place.
bool SemanticAnalyzer::rejectBareVariantValue(IdentExpr* ident,
                                              ResolvedType& type) {
    struct Match {
        std::string choice;
        const ChoiceInfo* info;
        std::string variant;
        bool hasPayload;
    };
    const auto folded = [](const std::string& text) {
        std::string lower = text;
        for (char& ch : lower) {
            ch = static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch)));
        }
        return lower;
    };
    std::vector<Match> exact;
    std::vector<Match> caseOnly;
    for (const auto& [choiceName, info] : analysisResult.choicesByName) {
        // Skip the lowercase canonical alias of a builtin choice
        // (`maybe` beside `Maybe`); one entry per choice.
        if (choiceName.empty() ||
            !std::isupper(static_cast<unsigned char>(choiceName.front()))) {
            continue;
        }
        for (const std::string& variant : info.variantOrder) {
            const auto it = info.variants.find(variant);
            const bool hasPayload =
                it != info.variants.end() && !it->second.payloadTypes.empty();
            if (variant == ident->name) {
                exact.push_back({choiceName, &info, variant, hasPayload});
            } else if (folded(variant) == folded(ident->name)) {
                caseOnly.push_back({choiceName, &info, variant, hasPayload});
            }
        }
    }
    const bool caseMiss = exact.empty();
    std::vector<Match>& matches = caseMiss ? caseOnly : exact;
    if (matches.empty()) {
        return false;
    }
    std::sort(matches.begin(), matches.end(),
              [](const Match& a, const Match& b) {
                  return a.choice < b.choice;
              });
    const auto example = [](const Match& match) {
        return "`val value: " +
               spelledChoiceType(match.choice, match.info) + " = " +
               match.variant + (match.hasPayload ? "(...)" : "") + "`";
    };
    std::string message;
    if (caseMiss) {
        message = "`" + ident->name +
                  "` is not a case spelling here; did you mean `" +
                  matches.front().variant + "`, a case of choice `" +
                  matches.front().choice +
                  "`? Cases are case-sensitive. Hint: construct the case "
                  "where the expected type is known, for example " +
                  example(matches.front()) + ".";
    } else if (matches.size() == 1) {
        message = "`" + ident->name + "` is a case of choice `" +
                  matches.front().choice +
                  "`, not a variable: a case is constructed where the "
                  "expected type is known. Hint: annotate the binding, for "
                  "example " +
                  example(matches.front()) +
                  ", or pass the case where a `" +
                  spelledChoiceType(matches.front().choice,
                                    matches.front().info) +
                  "` is expected.";
    } else {
        std::string choices;
        std::string examples;
        for (size_t i = 0; i < matches.size(); ++i) {
            if (i != 0) {
                choices += i + 1 == matches.size() ? " and " : ", ";
                examples += " or ";
            }
            choices += "`" + matches[i].choice + "`";
            examples += example(matches[i]);
        }
        message = "`" + ident->name + "` is a case of choices " + choices +
                  ", not a variable: a case is constructed where the "
                  "expected type is known, and the name alone does not say "
                  "which choice. Hint: annotate the binding with the "
                  "choice you mean, for example " +
                  examples +
                  ", or pass the case where that choice is expected.";
    }
    reportError(ident, message, "CAT0116");
    type = makeUnknownType(ident->name);
    return true;
}

// Bare-case sibling/generic inference. The rule is the one
// the annotation, return, concrete-argument, and
// comparison-operand forms already follow: a bare case is
// constructed where its expected type is determined. A branch
// tail (or generic-call argument) holding a bare case in an
// expected-type position is therefore analyzed once, after
// the sibling branches (or the generic binding from the other
// arguments / expected result) are known, against the unique
// candidate type that declares the case -- so branch and
// argument order never change the result, two sibling choices
// declaring the same case stay ambiguous (CAT0116), and a
// generic argument with no other binder stays CAT0116.

namespace {

Expr* blockTailExpr(BlockStmt* block) {
    if (!block || block->statements.empty()) {
        return nullptr;
    }
    auto* tail = dynamic_cast<ExprStmt*>(block->statements.back().get());
    return tail ? tail->expr.get() : nullptr;
}

} // namespace


namespace {

// Forward declarations for the candidate-generation helpers
// defined with the context-determination section below; the
// deferred sibling/generic resolution above it uses the same
// structural candidate rules.
ResolvedType peelRefType(ResolvedType type);
bool typeHasUnknownLeaf(const ResolvedType& type);
std::optional<ResolvedType> mergeCandidateTypes(
    const ResolvedType& left, const ResolvedType& right);
bool bareArgOptionViable(const ResolvedType& option,
                         const ResolvedType& pattern);
std::vector<ResolvedType> substitutedPayloadTemplates(
    const ChoiceInfo* info, const ResolvedType& choiceType,
    const std::string& variantName);

} // namespace

std::vector<std::string>
SemanticAnalyzer::bareCaseNamesInExpectedPosition(Expr* expr) const {
    if (!expr) {
        return {};
    }
    const auto isDeclaredCase = [this](const std::string& name) {
        for (const auto& [choiceName, info] : analysisResult.choicesByName) {
            (void)choiceName;
            if (info.variants.contains(name)) {
                return true;
            }
        }
        return false;
    };
    std::vector<std::string> caseNames;
    const auto addName = [&caseNames](const std::string& name) {
        if (std::find(caseNames.begin(), caseNames.end(), name) ==
            caseNames.end()) {
            caseNames.push_back(name);
        }
    };
    // Collect the bare cases sitting in positions an expected
    // type propagates into, or whose own context (a method
    // receiver, a closure return, an `is`/comparison operand,
    // a `Show` position) can determine them once a sibling or
    // generic binding supplies the outer type: the expression
    // itself, a payload argument, a nested if/pick branch
    // tail, a collection element, a generic call's argument,
    // an Anchor payload, a closure result, a method receiver
    // and its arguments. Names bound inside the construct
    // (closure parameters, block bindings, pick pattern
    // bindings, scan items) are variables, never cases, and
    // are not collected. Deferring a construct whose bare
    // case a concrete parameter or field already determines
    // is harmless: resolution falls back to the plain
    // analysis when no sibling candidate determines it.
    using BoundNames = std::unordered_set<std::string>;
    std::function<void(Expr*, BoundNames)> collect;
    std::function<void(BlockStmt*, BoundNames)> collectBlock;
    std::function<void(Stmt*, BoundNames&)> collectStmt;
    const std::function<void(const PickPattern*, BoundNames&)>
        collectPatternNames =
            [&](const PickPattern* pattern, BoundNames& bound) {
                if (!pattern) {
                    return;
                }
                if (pattern->kind == PickPatternKind::Binding &&
                    pattern->name != "_") {
                    bound.insert(pattern->name);
                }
                for (const auto& element : pattern->elements) {
                    collectPatternNames(element.get(), bound);
                }
            };
    collectBlock = [&](BlockStmt* block, BoundNames bound) {
        if (!block) {
            return;
        }
        for (auto& stmt : block->statements) {
            collectStmt(stmt.get(), bound);
        }
    };
    collectStmt = [&](Stmt* stmt, BoundNames& bound) {
        if (!stmt) {
            return;
        }
        if (auto* bind = dynamic_cast<BindingStmt*>(stmt)) {
            collect(bind->value.get(), bound);
            if (bind->tuplePattern) {
                collectPatternNames(bind->tuplePattern.get(), bound);
            } else if (!bind->name.empty()) {
                bound.insert(bind->name);
            }
        } else if (auto* tryStmt = dynamic_cast<TryStmt*>(stmt)) {
            collect(tryStmt->expr.get(), bound);
            if (!tryStmt->name.empty()) {
                bound.insert(tryStmt->name);
            }
            BoundNames failBound = bound;
            if (!tryStmt->failName.empty()) {
                failBound.insert(tryStmt->failName);
            }
            collectBlock(tryStmt->failBlock.get(), failBound);
        } else if (auto* assign = dynamic_cast<AssignStmt*>(stmt)) {
            collect(assign->target.get(), bound);
            collect(assign->value.get(), bound);
        } else if (auto* exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
            collect(exprStmt->expr.get(), bound);
        } else if (auto* returnStmt =
                       dynamic_cast<ReturnStmt*>(stmt)) {
            collect(returnStmt->value.get(), bound);
        } else if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
            collect(ifStmt->condition.get(), bound);
            collectBlock(ifStmt->thenBlock.get(), bound);
            collectBlock(ifStmt->elseBlock.get(), bound);
        } else if (auto* loop = dynamic_cast<LoopStmt*>(stmt)) {
            collect(loop->condition.get(), bound);
            collectBlock(loop->body.get(), bound);
        } else if (auto* scan = dynamic_cast<ScanStmt*>(stmt)) {
            collect(scan->iterable.get(), bound);
            BoundNames scanBound = bound;
            scanBound.insert(scan->itemName);
            if (!scan->indexName.empty()) {
                scanBound.insert(scan->indexName);
            }
            collectBlock(scan->body.get(), scanBound);
        } else if (auto* pick = dynamic_cast<PickStmt*>(stmt)) {
            collect(pick->value.get(), bound);
            for (auto& branch : pick->branches) {
                BoundNames branchBound = bound;
                collectPatternNames(branch.pattern.get(),
                                    branchBound);
                collectBlock(branch.body.get(), branchBound);
            }
        } else if (auto* nested = dynamic_cast<BlockStmt*>(stmt)) {
            collectBlock(nested, bound);
        } else if (auto* scope = dynamic_cast<ScopeStmt*>(stmt)) {
            collectBlock(scope->body.get(), bound);
        } else if (auto* raw = dynamic_cast<RawStmt*>(stmt)) {
            collectBlock(raw->body.get(), bound);
        }
    };
    collect = [&](Expr* node, BoundNames bound) {
        if (!node) {
            return;
        }
        if (auto* ident = dynamic_cast<IdentExpr*>(node)) {
            if (!bound.contains(ident->name) &&
                isDeclaredCase(ident->name)) {
                addName(ident->name);
            }
            return;
        }
        if (auto* closure = dynamic_cast<ClosureExpr*>(node)) {
            for (const auto& param : closure->params) {
                bound.insert(param.name);
            }
            collect(closure->bodyExpr.get(), bound);
            collectBlock(closure->bodyBlock.get(), bound);
            return;
        }
        if (auto* call = dynamic_cast<CallExpr*>(node)) {
            auto* calleeIdent =
                dynamic_cast<IdentExpr*>(call->callee.get());
            if (calleeIdent && !bound.contains(calleeIdent->name) &&
                isDeclaredCase(calleeIdent->name) &&
                !lookupFunctionSignature(calleeIdent->name)) {
                addName(calleeIdent->name);
            } else if (!calleeIdent) {
                collect(call->callee.get(), bound);
            }
            for (auto& arg : call->args) {
                collect(arg.get(), bound);
            }
            return;
        }
        if (auto* member = dynamic_cast<MemberExpr*>(node)) {
            collect(member->object.get(), bound);
            return;
        }
        if (auto* index = dynamic_cast<IndexExpr*>(node)) {
            collect(index->object.get(), bound);
            collect(index->index.get(), bound);
            return;
        }
        if (auto* binary = dynamic_cast<BinaryExpr*>(node)) {
            collect(binary->left.get(), bound);
            // The right side of `is` is a variant tag, not a
            // case construction.
            if (binary->op != "is") {
                collect(binary->right.get(), bound);
            }
            return;
        }
        if (auto* unary = dynamic_cast<UnaryExpr*>(node)) {
            collect(unary->operand.get(), bound);
            return;
        }
        if (auto* borrow = dynamic_cast<BorrowExpr*>(node)) {
            collect(borrow->target.get(), bound);
            return;
        }
        if (auto* tuple = dynamic_cast<TupleExpr*>(node)) {
            for (auto& element : tuple->elements) {
                collect(element.get(), bound);
            }
            return;
        }
        if (auto* shape = dynamic_cast<ShapeInitExpr*>(node)) {
            for (auto& field : shape->fields) {
                collect(field.value.get(), bound);
            }
            return;
        }
        if (auto* fstring = dynamic_cast<FStringExpr*>(node)) {
            for (auto& part : fstring->parts) {
                collect(part.expr.get(), bound);
            }
            return;
        }
        if (auto* ifExpr = dynamic_cast<IfExpr*>(node)) {
            collect(ifExpr->condition.get(), bound);
            collectBlock(ifExpr->thenBlock.get(), bound);
            collectBlock(ifExpr->elseBlock.get(), bound);
            return;
        }
        if (auto* pickExpr = dynamic_cast<PickExpr*>(node)) {
            collect(pickExpr->value.get(), bound);
            for (auto& branch : pickExpr->branches) {
                BoundNames branchBound = bound;
                collectPatternNames(branch.pattern.get(),
                                    branchBound);
                collectBlock(branch.body.get(), branchBound);
            }
            return;
        }
        if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(node)) {
            for (auto& element : arrayExpr->elements) {
                collect(element.get(), bound);
            }
            return;
        }
    };
    collect(expr, {});
    return caseNames;
}

bool SemanticAnalyzer::registerDeferredBareCase(Expr* expr, size_t index) {
    if (!expr || deferredBareCaseExprs.contains(expr)) {
        return false;
    }
    std::vector<std::string> caseNames =
        bareCaseNamesInExpectedPosition(expr);
    if (caseNames.empty()) {
        return false;
    }
    DeferredBareCaseExpr record;
    record.expr = expr;
    record.caseNames = std::move(caseNames);
    record.index = index;
    deferredBareCaseExprs[expr] = std::move(record);
    return true;
}

bool SemanticAnalyzer::bareCaseCandidateDetermines(
    Expr* expr, const std::vector<std::string>& caseNames,
    const ResolvedType& rawCandidate) const {
    ResolvedType candidate =
        numeric_literals::normalizeInferredLiteralType(rawCandidate);
    if (candidate.isUnknown() || candidate.isOpaqueExternal() ||
        candidate.name == "Never") {
        return false;
    }
    const std::string candidateView = candidate.viewKind;
    candidate = peelRefType(candidate);
    (void)caseNames;
    // The candidate must match the construct's outer shape
    // and determine every bare case inside it at the position
    // that case occupies: a direct case needs the candidate
    // itself to be its choice (a Vec[Color] sibling does not
    // construct a bare `green` branch), a collection literal
    // needs the same collection with an element type that
    // determines its elements, a closure needs an `fn`
    // candidate whose return type determines its results, and
    // a construct with its own determining context (a method
    // receiver, an `is`/comparison operand, a `Show`
    // position) needs the candidate to be the one type that
    // construct can produce. Anything else is a sibling
    // mismatch, never a determination by a type that merely
    // mentions the case's choice somewhere inside it.
    const auto subDetermines = [this](Expr* node,
                                      const ResolvedType& expected) {
        const std::vector<std::string> names =
            bareCaseNamesInExpectedPosition(node);
        if (names.empty() || bareCaseExprShadowed(node)) {
            const auto peek = peekBareCaseExprType(node);
            return !peek.has_value() ||
                   mergeCandidateTypes(peelRefType(*peek),
                                       peelRefType(expected))
                       .has_value() ||
                   bareArgOptionViable(*peek, expected);
        }
        return bareCaseCandidateDetermines(node, names, expected);
    };
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const ChoiceInfo* info = lookupChoiceForType(candidate);
        return info && info->variants.contains(ident->name);
    }
    if (auto* closure = dynamic_cast<ClosureExpr*>(expr)) {
        if (candidate.name != "Fn" || candidate.params.empty()) {
            return false;
        }
        if (candidate.params.size() - 1 != closure->params.size()) {
            // The sibling `fn` type still selects this closure
            // for the precise arity diagnostic.
            return true;
        }
        std::vector<Expr*> results;
        collectClosureResultExprs(closure, results);
        return std::all_of(
            results.begin(), results.end(), [&](Expr* result) {
                return subDetermines(result, candidate.params.back());
            });
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (isAnchorStaticConstructorCall(call->callee.get())) {
            return candidate.name == "Anchor" &&
                   candidate.params.size() == 1 &&
                   !call->args.empty() &&
                   subDetermines(call->args.front().get(),
                                 candidate.params.front());
        }
        if (auto* calleeIdent =
                dynamic_cast<IdentExpr*>(call->callee.get());
            calleeIdent &&
            !bareCaseOwners(calleeIdent->name).empty() &&
            !lookupFunctionSignature(calleeIdent->name)) {
            const ChoiceInfo* info = lookupChoiceForType(candidate);
            if (!info || !info->variants.contains(calleeIdent->name)) {
                return false;
            }
            const auto templates = substitutedPayloadTemplates(
                info, candidate, calleeIdent->name);
            for (size_t i = 0; i < call->args.size() &&
                                i < templates.size();
                 ++i) {
                if (!subDetermines(call->args[i].get(),
                                   templates[i])) {
                    return false;
                }
            }
            return true;
        }
    }
    if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(expr)) {
        const std::string expectedName = arrayExpr->isVec    ? "Vec"
                                         : arrayExpr->isSet  ? "Set"
                                         : arrayExpr->isMap  ? "Map"
                                                             : "Array";
        if (candidate.name != expectedName ||
            candidate.params.empty()) {
            return false;
        }
        for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
            const size_t pool = arrayExpr->isMap ? i % 2 : 0;
            if (pool >= candidate.params.size() ||
                !subDetermines(arrayExpr->elements[i].get(),
                               candidate.params[pool])) {
                return false;
            }
        }
        return true;
    }
    if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
        if (candidate.name != "Tuple" ||
            candidate.params.size() != tuple->elements.size()) {
            return false;
        }
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            if (!subDetermines(tuple->elements[i].get(),
                               candidate.params[i])) {
                return false;
            }
        }
        return true;
    }
    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        Expr* tails[] = {blockTailExpr(ifExpr->thenBlock.get()),
                         blockTailExpr(ifExpr->elseBlock.get())};
        return std::all_of(
            std::begin(tails), std::end(tails), [&](Expr* tail) {
                return !tail || subDetermines(tail, candidate);
            });
    }
    if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        return std::all_of(
            pickExpr->branches.begin(), pickExpr->branches.end(),
            [&](PickBranch& branch) {
                Expr* tail = blockTailExpr(branch.body.get());
                return !tail || subDetermines(tail, candidate);
            });
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        return (candidateView == "ref" ||
                candidateView == "ref mut") &&
               subDetermines(borrow->target.get(), candidate);
    }
    // Constructs with their own determining context, and
    // calls whose return type is already fixed: the candidate
    // determines the construct when exactly one type it can
    // produce merges with the candidate. The final analysis
    // against the candidate then runs the construct's own
    // context filter (method, tag, `Equal`, `Show`) with the
    // candidate as its expected result.
    const std::vector<ResolvedType> options =
        bareCaseConstructCandidates(expr);
    size_t merging = 0;
    for (const ResolvedType& option : options) {
        if (mergeCandidateTypes(peelRefType(option), candidate)
                .has_value()) {
            ++merging;
        }
    }
    return merging == 1;
}

bool SemanticAnalyzer::deferredBareCaseHasDeterminingCandidate(
    Expr* expr, const std::vector<ResolvedType>& candidates) const {
    const auto it = deferredBareCaseExprs.find(expr);
    if (it == deferredBareCaseExprs.end()) {
        return false;
    }
    // Exactly one distinct determining candidate, mirroring
    // resolveDeferredBareCase: two determining siblings stay
    // ambiguous and resolve last, with the CAT0116 tutor.
    std::vector<ResolvedType> determining;
    for (const ResolvedType& candidate : candidates) {
        if (!bareCaseCandidateDetermines(expr, it->second.caseNames,
                                         candidate)) {
            continue;
        }
        ResolvedType normalized =
            numeric_literals::normalizeInferredLiteralType(candidate);
        if (normalized.viewKind == "ref" ||
            normalized.viewKind == "ref mut") {
            normalized.viewKind.clear();
            normalized.viewScope.clear();
            normalized.scopeName.clear();
        }
        if (std::none_of(determining.begin(), determining.end(),
                         [&normalized](const ResolvedType& seen) {
                             return sameType(seen, normalized);
                         })) {
            determining.push_back(normalized);
        }
    }
    return determining.size() == 1;
}

bool SemanticAnalyzer::deferredBareCaseSelfDetermining(Expr* expr) {
    if (!expr) {
        return false;
    }
    // A construct whose own context or concrete subexpression
    // already determines its type resolves before its deferred
    // siblings, so its type can determine them in either
    // order. A construct whose bare cases only agree with
    // each other (both branch tails bare, both closure
    // returns bare) is not self-determining: agreement of
    // names alone never determines a type.
    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        Expr* tails[] = {blockTailExpr(ifExpr->thenBlock.get()),
                         blockTailExpr(ifExpr->elseBlock.get())};
        return std::any_of(std::begin(tails), std::end(tails),
                           [this](Expr* tail) {
                               return tail &&
                                      (bareCaseNamesInExpectedPosition(tail)
                                           .empty() ||
                                       deferredBareCaseSelfDetermining(tail));
                           });
    }
    if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        return std::any_of(
            pickExpr->branches.begin(), pickExpr->branches.end(),
            [this](PickBranch& branch) {
                Expr* tail = blockTailExpr(branch.body.get());
                return tail &&
                       (bareCaseNamesInExpectedPosition(tail).empty() ||
                        deferredBareCaseSelfDetermining(tail));
            });
    }
    if (auto* closure = dynamic_cast<ClosureExpr*>(expr)) {
        std::vector<Expr*> results;
        collectClosureResultExprs(closure, results);
        const bool concreteResult = std::any_of(
            results.begin(), results.end(), [this](Expr* result) {
                return bareCaseNamesInExpectedPosition(result)
                           .empty() ||
                       deferredBareCaseSelfDetermining(result);
            });
        if (!concreteResult) {
            return false;
        }
        const std::vector<ResolvedType> candidates =
            bareCaseConstructCandidates(expr);
        return candidates.size() == 1 &&
               !typeHasUnknownLeaf(candidates.front());
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (dynamic_cast<MemberExpr*>(call->callee.get())) {
            // A method receiver selected by its method, or a
            // `Show` position selected by the contract.
            const std::vector<ResolvedType> candidates =
                bareCaseConstructCandidates(expr);
            return candidates.size() == 1 &&
                   !typeHasUnknownLeaf(candidates.front());
        }
        // A concrete function (or closure variable) parameter
        // determines a bare argument exactly like an annotated
        // binding: `choose_pick(left)` needs no annotation on
        // the binding holding its result.
        if (auto* calleeIdent =
                dynamic_cast<IdentExpr*>(call->callee.get())) {
            std::vector<ResolvedType> paramTypes;
            bool concreteParams = false;
            if (const FunctionSignature* signature =
                    lookupFunctionSignature(calleeIdent->name);
                signature && !signature->isGeneric()) {
                paramTypes = signature->paramTypes;
                concreteParams = true;
            } else if (const auto symbol =
                           lookupSymbol(calleeIdent->name);
                       symbol &&
                       symbol->kind == SymbolKind::Variable &&
                       symbol->type.name == "Fn" &&
                       !symbol->type.params.empty()) {
                paramTypes.assign(symbol->type.params.begin(),
                                  symbol->type.params.end() - 1);
                concreteParams = true;
            }
            if (concreteParams) {
                for (size_t i = 0; i < call->args.size(); ++i) {
                    Expr* arg = call->args[i].get();
                    const std::vector<std::string> names =
                        bareCaseNamesInExpectedPosition(arg);
                    if (names.empty() || bareCaseExprShadowed(arg) ||
                        deferredBareCaseSelfDetermining(arg)) {
                        continue;
                    }
                    if (i >= paramTypes.size() ||
                        !bareCaseCandidateDetermines(
                            arg, names, peelRefType(paramTypes[i]))) {
                        return false;
                    }
                }
                return true;
            }
        }
        return std::any_of(
            call->args.begin(), call->args.end(),
            [this](std::unique_ptr<Expr>& arg) {
                return bareCaseNamesInExpectedPosition(arg.get())
                           .empty() ||
                       deferredBareCaseSelfDetermining(arg.get());
            });
    }
    if (auto* shape = dynamic_cast<ShapeInitExpr*>(expr)) {
        // A non-generic shape literal's field types determine
        // bare field values like annotated bindings.
        const ShapeInfo* info = lookupShape(shape->name);
        if (!info || !info->typeParams.empty()) {
            return false;
        }
        return std::all_of(
            shape->fields.begin(), shape->fields.end(),
            [this, info](const ShapeInitField& field) {
                const std::vector<std::string> names =
                    bareCaseNamesInExpectedPosition(field.value.get());
                if (names.empty() ||
                    bareCaseExprShadowed(field.value.get()) ||
                    deferredBareCaseSelfDetermining(
                        field.value.get())) {
                    return true;
                }
                const auto it = info->fields.find(field.name);
                return it != info->fields.end() &&
                       bareCaseCandidateDetermines(
                           field.value.get(), names,
                           peelRefType(it->second));
            });
    }
    if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(expr)) {
        // A concrete sibling element determines the pool; a
        // map's key and value pools determine separately, so
        // both pools need a concrete or self-determining
        // element before the literal resolves first.
        const auto poolDetermined = [this, arrayExpr](size_t pool) {
            bool any = false;
            for (size_t i = 0; i < arrayExpr->elements.size();
                 ++i) {
                if (arrayExpr->isMap && i % 2 != pool) {
                    continue;
                }
                any = true;
                Expr* element = arrayExpr->elements[i].get();
                if (bareCaseNamesInExpectedPosition(element)
                        .empty() ||
                    deferredBareCaseSelfDetermining(element)) {
                    return true;
                }
            }
            return !any;
        };
        return poolDetermined(0) &&
               (!arrayExpr->isMap || poolDetermined(1));
    }
    if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        // `is`, a comparison, and an operator method carry
        // their own determining context.
        const std::vector<ResolvedType> candidates =
            bareCaseConstructCandidates(expr);
        return candidates.size() == 1 &&
               !typeHasUnknownLeaf(candidates.front());
    }
    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        return deferredBareCaseSelfDetermining(member->object.get());
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        return deferredBareCaseSelfDetermining(index->object.get());
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        return deferredBareCaseSelfDetermining(borrow->target.get());
    }
    if (auto* unary = dynamic_cast<UnaryExpr*>(expr)) {
        return unary->op == "not" ||
               deferredBareCaseSelfDetermining(unary->operand.get());
    }
    if (auto* fstring = dynamic_cast<FStringExpr*>(expr)) {
        return std::all_of(
            fstring->parts.begin(), fstring->parts.end(),
            [this](FStringPart& part) {
                if (!part.expr ||
                    bareCaseNamesInExpectedPosition(part.expr.get())
                        .empty()) {
                    return true;
                }
                const std::vector<ResolvedType> candidates =
                    bareCaseConstructCandidates(part.expr.get());
                size_t viable = 0;
                for (const ResolvedType& candidate : candidates) {
                    if (!typeHasUnknownLeaf(candidate) &&
                        satisfiesContract(candidate, "Show", {},
                                          currentBounds)) {
                        ++viable;
                    }
                }
                return viable == 1;
            });
    }
    if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
        return std::all_of(
            tuple->elements.begin(), tuple->elements.end(),
            [this](std::unique_ptr<Expr>& element) {
                return bareCaseNamesInExpectedPosition(element.get())
                           .empty() ||
                       deferredBareCaseSelfDetermining(element.get());
            });
    }
    return false;
}

bool SemanticAnalyzer::tryDeferBareCaseExpr(
    Expr* expr, const ResolvedType* expectedType, bool valueRequired) {
    const auto it = deferredBareCaseExprs.find(expr);
    if (it == deferredBareCaseExprs.end() || expectedType ||
        !valueRequired) {
        return false;
    }
    // A local variable of the same name keeps its meaning (the
    // comparison-operand rule): `val green: Color = red` then a
    // branch tail or generic argument `green` reads the
    // variable, never constructs the case. The same holds for
    // a closure variable shadowing a generic function or a
    // payload case name in call position.
    const IdentExpr* head = dynamic_cast<const IdentExpr*>(expr);
    if (!head) {
        if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            head = dynamic_cast<const IdentExpr*>(call->callee.get());
        }
    }
    if (head) {
        const auto sym = lookupSymbol(head->name);
        if (sym && sym->kind == SymbolKind::Variable) {
            return false;
        }
    }
    it->second.scope = scopes.currentScope();
    it->second.lexicalDepth = lexicalScopeDepth;
    it->second.conditionalDepth = conditionalDepth;
    it->second.rawDepth = rawDepth;
    it->second.encountered = true;
    it->second.fnCategories = snapshotFnCategories();
    analysisResult.exprTypes[expr] = makeUnknownType();
    return true;
}

bool SemanticAnalyzer::deferredBareCaseEncountered(const Expr* expr) const {
    const auto it = deferredBareCaseExprs.find(expr);
    return it != deferredBareCaseExprs.end() && it->second.encountered;
}

void SemanticAnalyzer::eraseDeferredBareCase(const Expr* expr) {
    deferredBareCaseExprs.erase(expr);
}

ResolvedType SemanticAnalyzer::resolveDeferredBareCase(
    Expr* expr, const std::vector<ResolvedType>& candidates,
    std::string_view context) {
    const auto it = deferredBareCaseExprs.find(expr);
    if (it == deferredBareCaseExprs.end()) {
        return makeUnknownType();
    }
    const DeferredBareCaseExpr record = it->second;
    deferredBareCaseExprs.erase(it);

    // Distinct concrete candidates, in first-seen order: a
    // Never branch determines nothing, an unknown branch
    // already carries its own root error, and a borrowed
    // sibling determines the owned case type it borrows.
    std::vector<ResolvedType> distinct;
    for (const ResolvedType& rawCandidate : candidates) {
        ResolvedType candidate =
            numeric_literals::normalizeInferredLiteralType(rawCandidate);
        if (candidate.isUnknown() || candidate.isOpaqueExternal() ||
            candidate.name == "Never") {
            continue;
        }
        if (candidate.viewKind == "ref" ||
            candidate.viewKind == "ref mut") {
            candidate.viewKind.clear();
            candidate.viewScope.clear();
            candidate.scopeName.clear();
            if (candidate.category == TypeCategory::View &&
                lookupChoiceForType(candidate)) {
                candidate.category = TypeCategory::Owned;
            }
        }
        if (std::none_of(distinct.begin(), distinct.end(),
                         [&candidate](const ResolvedType& seen) {
                             return sameType(seen, candidate);
                         })) {
            distinct.push_back(candidate);
        }
    }

    // The unique candidate matching the construct's outer
    // shape and declaring its bare cases determines it
    // (`Color` for `green`, `Vec[Color]` for `vec[green]`,
    // `Maybe[Color]` for `Some(green)`): the expected type
    // then reaches each case through the ordinary
    // propagation positions.
    std::vector<ResolvedType> determining;
    for (const ResolvedType& candidate : distinct) {
        if (bareCaseCandidateDetermines(expr, record.caseNames,
                                        candidate)) {
            determining.push_back(candidate);
        }
    }

    const auto analyzeInRecordContext =
        [this, &record](const ResolvedType* expected) {
            Scope* savedScope = scopes.currentScope();
            const int savedLexicalDepth = lexicalScopeDepth;
            const int savedConditionalDepth = conditionalDepth;
            const int savedRawDepth = rawDepth;
            const bool savedStatementCall = statementCallPending;
            const FnCategoryState savedCategories =
                snapshotFnCategories();
            scopes.restoreScope(record.scope);
            lexicalScopeDepth = record.lexicalDepth;
            conditionalDepth = record.conditionalDepth;
            rawDepth = record.rawDepth;
            statementCallPending = false;
            restoreFnCategories(record.fnCategories);
            const ResolvedType result = analyzeExpr(record.expr, expected);
            restoreFnCategories(savedCategories);
            scopes.restoreScope(savedScope);
            lexicalScopeDepth = savedLexicalDepth;
            conditionalDepth = savedConditionalDepth;
            rawDepth = savedRawDepth;
            statementCallPending = savedStatementCall;
            return result;
        };

    if (determining.size() == 1) {
        return analyzeInRecordContext(&determining.front());
    }


    // A closure whose result is a bare case, against one
    // sibling `fn` type whose return type does not declare
    // it: the same mismatch, naming the case's choice and
    // the sibling return type. The closure is then analyzed
    // against its own case's type so the body surfaces its
    // own errors without a second bare-case root.
    if (determining.empty() && distinct.size() == 1) {
        if (auto* closure = dynamic_cast<ClosureExpr*>(expr);
            closure && distinct.front().name == "Fn" &&
            !distinct.front().params.empty()) {
            std::vector<Expr*> results;
            collectClosureResultExprs(closure, results);
            std::set<std::string> paramNames;
            for (const auto& param : closure->params) {
                paramNames.insert(param.name);
            }
            std::string caseName;
            for (Expr* result : results) {
                const IdentExpr* resultHead =
                    dynamic_cast<const IdentExpr*>(result);
                if (!resultHead) {
                    if (const auto* resultCall =
                            dynamic_cast<const CallExpr*>(result)) {
                        resultHead = dynamic_cast<const IdentExpr*>(
                            resultCall->callee.get());
                    }
                }
                if (resultHead &&
                    !paramNames.contains(resultHead->name) &&
                    std::find(record.caseNames.begin(),
                              record.caseNames.end(),
                              resultHead->name) !=
                        record.caseNames.end()) {
                    caseName = resultHead->name;
                    break;
                }
            }
            if (!caseName.empty()) {
                std::vector<std::string> owners;
                for (const auto& [choiceName, info] :
                     analysisResult.choicesByName) {
                    if (!choiceName.empty() &&
                        std::isupper(static_cast<unsigned char>(
                            choiceName.front())) &&
                        info.variants.contains(caseName)) {
                        owners.push_back(choiceName);
                    }
                }
                std::sort(owners.begin(), owners.end());
                if (!owners.empty()) {
                    std::string ownerPhrase;
                    for (size_t i = 0; i < owners.size(); ++i) {
                        if (i != 0) {
                            ownerPhrase +=
                                i + 1 == owners.size() ? " and " : ", ";
                        }
                        ownerPhrase += "`" + owners[i] + "`";
                    }
                    const ResolvedType& candidate = distinct.front();
                    const ResolvedType& returnType =
                        candidate.params.back();
                    std::string message =
                        "`" + caseName + "` is a case of " +
                        (owners.size() == 1 ? "choice " : "choices ") +
                        ownerPhrase;
                    if (context == "generic") {
                        message +=
                            ", but this argument's type is inferred "
                            "as `" +
                            candidate.describeDiagnostic() +
                            "` from the other arguments or the "
                            "expected result. Hint: make this closure "
                            "return `" +
                            returnType.describeDiagnostic() + "`";
                    } else if (context == "collection") {
                        message +=
                            ", but the other elements produce `" +
                            candidate.describeDiagnostic() +
                            "`. Hint: make this closure return `" +
                            returnType.describeDiagnostic() + "`";
                    } else if (context == "return") {
                        message +=
                            ", but the other returns produce `" +
                            candidate.describeDiagnostic() +
                            "`. Hint: make this closure return `" +
                            returnType.describeDiagnostic() + "`";
                    } else {
                        message +=
                            ", but the other branches produce `" +
                            candidate.describeDiagnostic() +
                            "`. Hint: make this closure return `" +
                            returnType.describeDiagnostic() + "`";
                    }
                    if (const ChoiceInfo* returnInfo =
                            lookupChoiceForType(returnType)) {
                        message += " (its cases are " +
                                   joinNames(returnInfo->variantOrder) +
                                   ")";
                    }
                    message += ", or change the other side to return " +
                               (owners.size() == 1
                                    ? "`" + owners.front() + "`"
                                    : std::string("one of those choices")) +
                               ".";
                    reportError(expr, message, "CAT0101");
                    ResolvedType modified = candidate;
                    ResolvedType ownerType;
                    ownerType.name = owners.front();
                    ownerType.category = TypeCategory::Owned;
                    if (const ChoiceInfo* ownerInfo =
                            lookupChoice(owners.front())) {
                        for (const std::string& param :
                             ownerInfo->typeParams) {
                            ownerType.params.push_back(
                                makeUnknownType(param));
                        }
                    }
                    if (modified.params.size() - 1 ==
                        closure->params.size()) {
                        modified.params.back() = ownerType;
                        analyzeInRecordContext(&modified);
                    } else {
                        analyzeInRecordContext(nullptr);
                    }
                    analysisResult.exprTypes[expr] = makeUnknownType();
                    return makeUnknownType();
                }
            }
        }
    }

    // One candidate, and it does not declare the case: that is
    // a type mismatch naming both sides, not a missing
    // annotation. Only the direct case form gets the tailored
    // message; a nested form keeps the ordinary CAT0116 from
    // analyzing it without an expected type.
    const IdentExpr* head = dynamic_cast<const IdentExpr*>(expr);
    const CallExpr* directCall = dynamic_cast<const CallExpr*>(expr);
    if (!head && directCall) {
        head = dynamic_cast<const IdentExpr*>(directCall->callee.get());
    }
    const bool directCase =
        head && std::find(record.caseNames.begin(), record.caseNames.end(),
                          head->name) != record.caseNames.end() &&
        (dynamic_cast<const IdentExpr*>(expr) != nullptr ||
         directCall != nullptr);
    if (determining.empty() && distinct.size() == 1 && directCase) {
        std::vector<std::string> owners;
        for (const auto& [choiceName, info] : analysisResult.choicesByName) {
            if (!choiceName.empty() &&
                std::isupper(static_cast<unsigned char>(choiceName.front())) &&
                info.variants.contains(head->name)) {
                owners.push_back(choiceName);
            }
        }
        std::sort(owners.begin(), owners.end());
        std::string ownerPhrase;
        for (size_t i = 0; i < owners.size(); ++i) {
            if (i != 0) {
                ownerPhrase += i + 1 == owners.size() ? " and " : ", ";
            }
            ownerPhrase += "`" + owners[i] + "`";
        }
        const ResolvedType& candidate = distinct.front();
        const std::string spelled =
            "`" + head->name + (directCall ? "(...)" : "") + "`";
        std::string message = spelled + " is a case of " +
            (owners.size() == 1 ? "choice " : "choices ") + ownerPhrase;
        std::string ownerType;
        if (owners.size() == 1) {
            ownerType = spelledChoiceType(owners.front(),
                                          lookupChoice(owners.front()));
        }
        if (context == "generic") {
            message += ", but this argument's type is inferred as `" +
                       candidate.describeDiagnostic() +
                       "` from the other arguments or the expected "
                       "result. Hint: pass a `" +
                       candidate.describeDiagnostic() + "` value here, or make the "
                       "other arguments and the expected result " +
                       (ownerType.empty()
                            ? "one of those choices"
                            : "`" + ownerType + "`") +
                       " so the case is constructed where that type is "
                       "expected.";
        } else {
            const bool collection = context == "collection";
            const bool returns = context == "return";
            message += collection
                ? ", but the other elements produce `"
                : returns ? ", but the other returns produce `"
                          : ", but the other branches produce `";
            message += candidate.describeDiagnostic() +
                       "`. Hint: make this " +
                       (collection ? "element"
                                   : returns ? "return" : "branch") +
                       " produce `" + candidate.describeDiagnostic() + "`";
            if (const ChoiceInfo* candidateInfo =
                    lookupChoiceForType(candidate)) {
                message += " (its cases are " +
                           joinNames(candidateInfo->variantOrder) + ")";
            }
            message += collection
                ? ", or change the other elements to "
                : returns ? ", or change the other returns to "
                          : ", or change the other branches to ";
            message += (ownerType.empty()
                            ? std::string("one of those choices")
                            : "`" + ownerType + "`") +
                       ".";
        }
        reportError(expr, message, "CAT0101");
        if (directCall) {
            // Surface the payload arguments' own errors; the
            // constructor itself is the mismatch above.
            analysisResult.exprTypes[directCall->callee.get()] =
                makeUnknownType(head->name);
            for (const auto& arg : directCall->args) {
                Scope* savedScope = scopes.currentScope();
                const int savedLexicalDepth = lexicalScopeDepth;
                const int savedConditionalDepth = conditionalDepth;
                const int savedRawDepth = rawDepth;
                const FnCategoryState savedCategories =
                    snapshotFnCategories();
                scopes.restoreScope(record.scope);
                lexicalScopeDepth = record.lexicalDepth;
                conditionalDepth = record.conditionalDepth;
                rawDepth = record.rawDepth;
                restoreFnCategories(record.fnCategories);
                analyzeExpr(arg.get());
                restoreFnCategories(savedCategories);
                scopes.restoreScope(savedScope);
                lexicalScopeDepth = savedLexicalDepth;
                conditionalDepth = savedConditionalDepth;
                rawDepth = savedRawDepth;
            }
        }
        analysisResult.exprTypes[expr] = makeUnknownType(head->name);
        return makeUnknownType(head->name);
    }

    // No determining candidate (no sibling binder, or two
    // sibling choices both declare the case): a construct
    // with no determining context of its own gets one
    // CAT0116 root naming its candidate type; a construct
    // with its own context (method receiver, `is`, comparison,
    // `Show` position, concrete call) goes through the
    // ordinary analysis, which determines or rejects it
    // there.
    if (deferredBareCaseSelfDetermining(expr)) {
        // The construct's own inner context already proves its
        // type (a nested collection with a concrete sibling, a
        // closure with a concrete sibling return, a receiver
        // selected by its method): plain analysis constructs
        // it, no annotation root on top.
        return analyzeInRecordContext(nullptr);
    }
    const bool withoutOwnContext =
        dynamic_cast<ClosureExpr*>(expr) ||
        dynamic_cast<ArrayExpr*>(expr) ||
        dynamic_cast<TupleExpr*>(expr) ||
        dynamic_cast<IfExpr*>(expr) ||
        dynamic_cast<PickExpr*>(expr) ||
        (directCall &&
         (isAnchorStaticConstructorCall(directCall->callee.get()) ||
          (head && !bareCaseOwners(head->name).empty()) ||
          (head && lookupFunctionSignature(head->name) &&
           !lookupFunctionSignature(head->name)
                ->typeParams.empty())));
    if (withoutOwnContext) {
        Scope* savedScope = scopes.currentScope();
        const int savedLexicalDepth = lexicalScopeDepth;
        const int savedConditionalDepth = conditionalDepth;
        const int savedRawDepth = rawDepth;
        const bool savedStatementCall = statementCallPending;
        const FnCategoryState savedCategories = snapshotFnCategories();
        scopes.restoreScope(record.scope);
        lexicalScopeDepth = record.lexicalDepth;
        conditionalDepth = record.conditionalDepth;
        rawDepth = record.rawDepth;
        statementCallPending = false;
        restoreFnCategories(record.fnCategories);
        ResolvedType withoutType;
        const bool handled =
            analyzeBareConstructWithoutContext(expr, withoutType);
        restoreFnCategories(savedCategories);
        scopes.restoreScope(savedScope);
        lexicalScopeDepth = savedLexicalDepth;
        conditionalDepth = savedConditionalDepth;
        rawDepth = savedRawDepth;
        statementCallPending = savedStatementCall;
        if (handled) {
            return withoutType;
        }
    }
    return analyzeInRecordContext(nullptr);
}


void SemanticAnalyzer::resolveDeferredBranchTails(
    const std::vector<Expr*>& tails,
    std::vector<ResolvedType>& branchTypes,
    std::string_view context) {
    std::vector<ResolvedType> candidates;
    for (size_t i = 0; i < tails.size() && i < branchTypes.size(); ++i) {
        if (tails[i] && deferredBareCaseEncountered(tails[i])) {
            continue;
        }
        candidates.push_back(branchTypes[i]);
    }
    std::vector<size_t> pending;
    for (size_t i = 0; i < tails.size() && i < branchTypes.size(); ++i) {
        if (!tails[i]) {
            continue;
        }
        if (!deferredBareCaseEncountered(tails[i])) {
            eraseDeferredBareCase(tails[i]);
            continue;
        }
        pending.push_back(i);
    }
    // Resolve in determination order, not source order: a
    // tail with a determining candidate, or a construct whose
    // own inner sibling determines it, resolves first and its
    // type joins the candidate pool for the remaining tails
    // (`if flag { if flag { make() } else { green } } else
    // { red }` and its mirror both resolve). Tails nothing
    // determines resolve last, with the CAT0116 tutor.
    while (!pending.empty()) {
        bool progressed = false;
        for (size_t at = 0; at < pending.size();) {
            const size_t i = pending[at];
            if (!deferredBareCaseHasDeterminingCandidate(tails[i],
                                                         candidates) &&
                !deferredBareCaseSelfDetermining(tails[i])) {
                ++at;
                continue;
            }
            const ResolvedType resolved =
                resolveDeferredBareCase(tails[i], candidates, context);
            branchTypes[i] = resolved;
            if (!resolved.isUnknown() && !resolved.isOpaqueExternal() &&
                resolved.name != "Never") {
                candidates.push_back(resolved);
            }
            pending.erase(pending.begin() +
                          static_cast<std::ptrdiff_t>(at));
            progressed = true;
        }
        if (!progressed) {
            break;
        }
    }
    const bool hasConcreteCandidate = std::any_of(
        candidates.begin(), candidates.end(),
        [](const ResolvedType& candidate) {
            return !candidate.isUnknown() &&
                   !candidate.isOpaqueExternal() &&
                   candidate.name != "Never";
        });
    bool reportedUndeterminedRoot = false;
    for (const size_t i : pending) {
        // Several deferred constructs that nothing determines
        // have one undetermined root per pool, not one
        // CAT0116 per construct: the first reports it, the
        // rest are analyzed
        // against their own first candidate only so payload
        // and nested errors still surface without a cascade.
        if (!hasConcreteCandidate && reportedUndeterminedRoot) {
            const DeferredBareCaseExpr record =
                deferredBareCaseExprs.at(tails[i]);
            eraseDeferredBareCase(tails[i]);
            const std::vector<ResolvedType> own =
                bareCaseConstructCandidates(tails[i]);
            if (!own.empty()) {
                Scope* savedScope = scopes.currentScope();
                const int savedLexicalDepth = lexicalScopeDepth;
                const int savedConditionalDepth = conditionalDepth;
                const int savedRawDepth = rawDepth;
                const FnCategoryState savedCategories =
                    snapshotFnCategories();
                scopes.restoreScope(record.scope);
                lexicalScopeDepth = record.lexicalDepth;
                conditionalDepth = record.conditionalDepth;
                rawDepth = record.rawDepth;
                restoreFnCategories(record.fnCategories);
                analyzeExpr(tails[i], &own.front());
                restoreFnCategories(savedCategories);
                scopes.restoreScope(savedScope);
                lexicalScopeDepth = savedLexicalDepth;
                conditionalDepth = savedConditionalDepth;
                rawDepth = savedRawDepth;
            }
            analysisResult.exprTypes[tails[i]] = makeUnknownType();
            branchTypes[i] = makeUnknownType();
            continue;
        }
        const ResolvedType resolved =
            resolveDeferredBareCase(tails[i], candidates, context);
        if (!hasConcreteCandidate && resolved.isUnknown()) {
            reportedUndeterminedRoot = true;
        }
        // A collection element stays unknown (its root error
        // is already reported); a branch tail becomes Never
        // for unification against the concrete sibling.
        branchTypes[i] = resolved.isUnknown() && hasConcreteCandidate &&
                context != "collection"
            ? makePlainType("Never")
            : resolved;
    }
}

// Bare-case scrutinee inference. The same expected-type rule
// as the sibling, generic-argument, and collection-element
// forms: a bare case is constructed where its expected type
// is already determined. For a `pick` scrutinee the branch
// patterns are that determination -- exactly one visible
// choice declaring every variant pattern and the scrutinee
// case -- and for a `try` operand the statement itself names
// the `Result`. Generic type arguments of that choice are
// bound from nested patterns and from the payload arguments
// (a bare payload case by its unique owner before the one
// analysis of the scrutinee, a concrete payload by its type
// after it), so `pick on(7) { on(v) { v } off { 0 } }` and
// `pick on(green) { on(red) { 1 } ... }` both determine
// their `Flag[...]`. No determining pattern, two candidate
// choices, or a type argument nothing binds stays the
// ordinary CAT0116 tutor (never a guess from the case name's
// uniqueness alone); a scrutinee case of another choice than
// the patterns is a CAT0101 mismatch naming both sides, and
// patterns that agree on no choice keep the CAT0108
// unknown-variant diagnostic against the anchored choice.

namespace {

bool inferredTypeHasUnknownLeaf(const ResolvedType& type) {
    return type.isUnknown() ||
        std::any_of(type.params.begin(), type.params.end(),
                    inferredTypeHasUnknownLeaf);
}

// Fill unknown leaves of `slot` from `actual`; a concrete
// slot keeps its meaning on conflict (the analysis against
// it reports the mismatch), so this never invents a type.
void mergeInferredType(ResolvedType& slot, const ResolvedType& actual) {
    if (actual.isUnknown() || actual.isOpaqueExternal()) {
        return;
    }
    if (slot.isUnknown()) {
        slot = actual;
        return;
    }
    if (slot.name != actual.name ||
        slot.params.size() != actual.params.size() ||
        (!slot.nominalIdentity.empty() &&
         !actual.nominalIdentity.empty() &&
         slot.nominalIdentity != actual.nominalIdentity)) {
        return;
    }
    for (size_t i = 0; i < slot.params.size(); ++i) {
        mergeInferredType(slot.params[i], actual.params[i]);
    }
}

// A payload template copy whose unknown leaves are tagged
// with the choice parameter they came from: write the
// bindings a pre/post-bind walk filled into it back into
// the choice type's parameters.
void extractTemplateBindings(const ResolvedType& original,
                             const ResolvedType& filled,
                             const ChoiceInfo* info,
                             ResolvedType& choiceType) {
    if (original.isUnknown()) {
        for (size_t i = 0; i < info->typeParams.size() &&
                            i < choiceType.params.size();
             ++i) {
            if (info->typeParams[i] == original.name) {
                mergeInferredType(choiceType.params[i], filled);
            }
        }
        return;
    }
    if (original.params.size() != filled.params.size() ||
        original.name != filled.name) {
        return;
    }
    for (size_t i = 0; i < original.params.size(); ++i) {
        extractTemplateBindings(original.params[i], filled.params[i],
                                info, choiceType);
    }
}

std::vector<ResolvedType> substitutedPayloadTemplates(
    const ChoiceInfo* info, const ResolvedType& choiceType,
    const std::string& variantName) {
    const auto variantIt = info->variants.find(variantName);
    if (variantIt == info->variants.end()) {
        return {};
    }
    std::unordered_map<std::string, ResolvedType> bindings;
    for (size_t i = 0; i < info->typeParams.size() &&
                        i < choiceType.params.size();
         ++i) {
        bindings[info->typeParams[i]] = choiceType.params[i];
    }
    std::vector<ResolvedType> templates;
    for (const ResolvedType& payload : variantIt->second.payloadTypes) {
        templates.push_back(substituteType(payload, bindings));
    }
    return templates;
}

std::string foldedCaseName(const std::string& text) {
    std::string lower = text;
    for (char& ch : lower) {
        ch = static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch)));
    }
    return lower;
}

// An inferred choice type must obey the same borrowed
// payload rule as a spelled one (the type catalog rejects
// `Flag[Str]` at the annotation): the tracked carriers
// `Maybe[ref T]`, `Maybe[Span[T]]`, and
// `Result[ref T, ArenaError]` are the only exceptions.
bool inferredChoiceStoresBorrow(const ResolvedType& type) {
    const bool trackedMaybeRef =
        type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().isView() &&
        type.params.front().viewKind == "ref" &&
        type.params.front().scopeName.empty() &&
        type.params.front().viewScope.empty();
    const bool trackedMaybeSpan =
        type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().name == "Span" &&
        !type.params.front().isView() &&
        type.params.front().params.size() == 1 &&
        type.params.front().viewKind.empty() &&
        type.params.front().scopeName.empty() &&
        type.params.front().viewScope.empty();
    const bool trackedArenaResult =
        type.name == "Result" && type.params.size() == 2 &&
        type.params.front().isView() &&
        type.params.front().viewScope.empty() &&
        ((type.params[1].name == "ArenaError" &&
          type.params[1].params.empty() &&
          type.params[1].viewKind.empty()) ||
         (type.params.front().name == "CStr" &&
          type.params.front().viewKind == "raw" &&
          type.params[1].name == "CStrError" &&
          type.params[1].params.empty() &&
          type.params[1].viewKind.empty()));
    if (trackedMaybeRef || trackedMaybeSpan || trackedArenaResult) {
        return false;
    }
    return std::any_of(type.params.begin(), type.params.end(),
                       hasBorrowedStorageType);
}

} // namespace

std::vector<std::pair<std::string, const ChoiceInfo*>>
SemanticAnalyzer::visibleBareCaseChoices() const {
    std::vector<std::pair<std::string, const ChoiceInfo*>> choices;
    std::vector<std::string> seen;
    for (const auto& [name, info] : analysisResult.choicesByName) {
        // Skip the lowercase canonical alias of a builtin
        // choice (`maybe` beside `Maybe`); one entry per
        // choice, deduplicated by nominal identity so an
        // imported choice under two aliases stays one
        // candidate.
        if (name.empty() ||
            !std::isupper(static_cast<unsigned char>(name.front()))) {
            continue;
        }
        const std::string identity = typeCatalog.nominalIdentityFor(name);
        const std::string key = identity.empty() ? name : identity;
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
            continue;
        }
        seen.push_back(key);
        choices.emplace_back(name, &info);
    }
    std::sort(choices.begin(), choices.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return choices;
}

std::vector<std::pair<std::string, const ChoiceInfo*>>
SemanticAnalyzer::bareCaseOwners(const std::string& caseName) const {
    std::vector<std::pair<std::string, const ChoiceInfo*>> owners;
    for (const auto& choice : visibleBareCaseChoices()) {
        if (choice.second->variants.contains(caseName)) {
            owners.push_back(choice);
        }
    }
    return owners;
}

ResolvedType SemanticAnalyzer::bareCaseChoiceType(
    const std::string& name, const ChoiceInfo* info) const {
    ResolvedType type = makeOwnedType(name);
    type.nominalIdentity = typeCatalog.nominalIdentityFor(name);
    // Type arguments start as unknown leaves tagged with the
    // parameter name, so template walks can write bindings
    // back to the parameter they came from.
    for (const std::string& param : info->typeParams) {
        type.params.push_back(makeUnknownType(param));
    }
    return type;
}


IdentExpr* SemanticAnalyzer::bareCaseHead(Expr* expr,
                                          bool& shadowed) const {
    IdentExpr* head = dynamic_cast<IdentExpr*>(expr);
    if (!head) {
        if (auto* call = dynamic_cast<CallExpr*>(expr)) {
            head = dynamic_cast<IdentExpr*>(call->callee.get());
        }
    }
    shadowed = false;
    if (head) {
        const auto sym = lookupSymbol(head->name);
        shadowed = sym && sym->kind == SymbolKind::Variable;
    }
    return head;
}

// One structural walk over the expected-type positions of a
// scrutinee (the form itself, payload arguments, nested
// if/pick tails, collection elements, generic-call
// arguments, an Anchor payload), in three modes around the
// scrutinee's single analysis against the expected type:
// Prebind fills unknown leaves from the bare cases inside
// (`on(green)` binds `Flag[Color]` by green's unique
// owner, a collection literal by its shape), Postbind fills
// them from the concrete payload types the analysis
// produced (`on(7)` binds `Flag[Int32]`, `on(value)` in a
// generic body binds `Flag[T]`), and Apply writes the
// filled type back over the recorded expression and
// constructor types so ownership, MIR, and the backend see
// the determined type. Merging only fills unknown leaves
// of a same-shaped type, so a form whose type is something
// else (a generic call's other argument) is untouched, and
// nothing here guesses a type the form does not determine.
void SemanticAnalyzer::walkBareCaseExpected(ResolvedType& slot,
                                            Expr* expr,
                                            BareCaseWalk mode) {
    if (!expr) {
        return;
    }
    bool shadowed = false;
    IdentExpr* head = bareCaseHead(expr, shadowed);
    auto* call = dynamic_cast<CallExpr*>(expr);

    if (mode == BareCaseWalk::Apply) {
        if (auto it = analysisResult.exprTypes.find(expr);
            it != analysisResult.exprTypes.end()) {
            mergeInferredType(it->second, slot);
        }
    }

    if (mode == BareCaseWalk::Prebind && slot.isUnknown()) {
        if (head && !shadowed) {
            const auto owners = bareCaseOwners(head->name);
            if (owners.size() == 1) {
                slot = bareCaseChoiceType(owners.front().first,
                                          owners.front().second);
                // Fall through to the payload recursion below.
            } else if (call &&
                       isAnchorStaticConstructorCall(call->callee.get())) {
                slot = makeOwnedType("Anchor");
                slot.params.push_back(makeUnknownType());
                for (auto& arg : call->args) {
                    walkBareCaseExpected(slot.params.front(),
                                         arg.get(), mode);
                }
                return;
            } else if (call) {
                const FunctionSignature* signature =
                    lookupFunctionSignature(head->name);
                if (signature && signature->isGeneric()) {
                    for (auto& arg : call->args) {
                        walkBareCaseExpected(slot, arg.get(), mode);
                    }
                }
                return;
            } else {
                return;
            }
        } else if (auto* array = dynamic_cast<ArrayExpr*>(expr)) {
            if (array->isMap) {
                slot = makeOwnedType("Map");
                slot.params.push_back(makeUnknownType());
                slot.params.push_back(makeUnknownType());
            } else {
                slot = makeOwnedType(array->isVec    ? "Vec"
                                     : array->isSet  ? "Set"
                                                     : "Array");
                slot.params.push_back(makeUnknownType());
                if (!array->isVec && !array->isSet) {
                    slot.params.push_back(makePlainType(
                        std::to_string(array->elements.size())));
                }
            }
            // Fall through to the element recursion below.
        } else if (dynamic_cast<IfExpr*>(expr) ||
                   dynamic_cast<PickExpr*>(expr)) {
            // Fall through to the tail recursion below.
        } else {
            return;
        }
    }

    if (const ChoiceInfo* info = lookupChoiceForType(slot);
        info && head && !shadowed &&
        info->variants.contains(head->name)) {
        const auto templates =
            substitutedPayloadTemplates(info, slot, head->name);
        if (mode == BareCaseWalk::Apply) {
            if (auto it = analysisResult.choiceConstructors.find(expr);
                it != analysisResult.choiceConstructors.end()) {
                mergeInferredType(it->second.resultType, slot);
                for (size_t i = 0;
                     i < it->second.payloadTypes.size() &&
                     i < templates.size();
                     ++i) {
                    mergeInferredType(it->second.payloadTypes[i],
                                      templates[i]);
                }
            }
        }
        if (call) {
            for (size_t i = 0; i < call->args.size() &&
                                i < templates.size();
                 ++i) {
                ResolvedType filled = templates[i];
                walkBareCaseExpected(filled, call->args[i].get(),
                                     mode);
                if (mode != BareCaseWalk::Apply) {
                    extractTemplateBindings(templates[i], filled,
                                            info, slot);
                }
            }
        }
        return;
    }
    if (slot.name == "Anchor" && slot.params.size() == 1 && call &&
        isAnchorStaticConstructorCall(call->callee.get())) {
        for (auto& arg : call->args) {
            walkBareCaseExpected(slot.params.front(), arg.get(),
                                 mode);
        }
        return;
    }
    if (auto* array = dynamic_cast<ArrayExpr*>(expr)) {
        const std::string expectedName = array->isVec    ? "Vec"
                                         : array->isSet  ? "Set"
                                         : array->isMap  ? "Map"
                                                         : "Array";
        if (slot.name == expectedName && !slot.params.empty()) {
            for (size_t i = 0; i < array->elements.size(); ++i) {
                const size_t at = array->isMap ? i % 2 : 0;
                if (at < slot.params.size()) {
                    walkBareCaseExpected(slot.params[at],
                                         array->elements[i].get(),
                                         mode);
                }
            }
        }
        return;
    }
    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        walkBareCaseExpected(slot,
                             blockTailExpr(ifExpr->thenBlock.get()),
                             mode);
        walkBareCaseExpected(slot,
                             blockTailExpr(ifExpr->elseBlock.get()),
                             mode);
        return;
    }
    if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        for (auto& branch : pickExpr->branches) {
            walkBareCaseExpected(slot,
                                 blockTailExpr(branch.body.get()),
                                 mode);
        }
        return;
    }
    if (call && head && !shadowed) {
        const FunctionSignature* signature =
            lookupFunctionSignature(head->name);
        if (signature && signature->isGeneric()) {
            for (auto& arg : call->args) {
                walkBareCaseExpected(slot, arg.get(), mode);
            }
            return;
        }
    }
    if (mode == BareCaseWalk::Postbind) {
        if (const ResolvedType* actual = lookupExprType(expr)) {
            mergeInferredType(
                slot,
                numeric_literals::normalizeInferredLiteralType(
                    *actual));
        }
    }
}

// Bind unknown leaves from nested variant patterns:
// `on(red)` against `Flag[?T]` binds `T` to the unique
// choice declaring `red`. A binding pattern (a lowercase
// name no choice declares) binds nothing; a pattern the
// slot choice does not declare is left for the ordinary
// CAT0108 pattern validation.
void SemanticAnalyzer::prebindBareCasePattern(ResolvedType& slot,
                                              PickPattern* pattern) {
    if (!pattern || pattern->kind == PickPatternKind::Wildcard) {
        return;
    }
    if (pattern->kind == PickPatternKind::Tuple) {
        if (slot.name == "Tuple" &&
            slot.params.size() == pattern->elements.size()) {
            for (size_t i = 0; i < pattern->elements.size(); ++i) {
                prebindBareCasePattern(slot.params[i],
                                       pattern->elements[i].get());
            }
        }
        return;
    }
    if (pattern->kind == PickPatternKind::Binding &&
        bareCaseOwners(pattern->name).empty()) {
        return;
    }
    if (slot.isUnknown()) {
        const auto owners = bareCaseOwners(pattern->name);
        if (owners.size() != 1) {
            return;
        }
        slot = bareCaseChoiceType(owners.front().first,
                                  owners.front().second);
    }
    const ChoiceInfo* info = lookupChoiceForType(slot);
    if (!info || !info->variants.contains(pattern->name)) {
        return;
    }
    const auto templates =
        substitutedPayloadTemplates(info, slot, pattern->name);
    for (size_t i = 0; i < pattern->elements.size() &&
                        i < templates.size();
         ++i) {
        ResolvedType filled = templates[i];
        prebindBareCasePattern(filled, pattern->elements[i].get());
        extractTemplateBindings(templates[i], filled, info, slot);
    }
}

// After the scrutinee's one analysis: a type argument
// nothing bound, or a borrowed payload the spelled type
// would reject, is reported here instead of letting an
// unknown or borrowed choice type reach pattern validation
// and the backend. Returns false when it reported (the
// caller then treats the picked type as unknown, so branch
// bodies do not cascade). The caller only asks when the
// scrutinee analysis itself reported nothing.
bool SemanticAnalyzer::checkInferredBareCaseType(
    Expr* expr, const std::string& caseSpelled,
    const std::string& choiceName, const ChoiceInfo* info,
    const ResolvedType& type, bool tryContext) {
    std::vector<std::string> undetermined;
    for (size_t i = 0; i < info->typeParams.size() &&
                        i < type.params.size();
         ++i) {
        if (inferredTypeHasUnknownLeaf(type.params[i])) {
            undetermined.push_back(info->typeParams[i]);
        }
    }
    if (!undetermined.empty()) {
        const std::string spelled = spelledChoiceType(choiceName, info);
        std::string message =
            "`" + caseSpelled + "` is a case of choice `" + choiceName +
            "`, and " +
            (tryContext ? std::string("`try` determines `Result`")
                        : "the pick patterns determine `" + choiceName +
                              "`") +
            ", but nothing determines its type argument" +
            (undetermined.size() == 1 ? " " : "s ") +
            joinNames(undetermined) + ". Hint: ";
        if (tryContext) {
            message +=
                "annotate the outcome first, for example `val outcome: " +
                spelled + " = " + exampleCase(info) +
                "`, then `try outcome`; or declare the binding type "
                "and propagate the failure from a `Result`-returning "
                "function so both type arguments are known.";
        } else {
            message +=
                "annotate the value first, for example `val value: " +
                spelled + " = " + exampleCase(info) +
                "`, then `pick value { ... }`; or construct a case "
                "whose payload determines " +
                joinNames(undetermined) + ".";
        }
        reportError(expr, message, "CAT0116");
        return false;
    }
    if (inferredChoiceStoresBorrow(type)) {
        reportError(
            expr,
            "Type `" + type.describeDiagnostic() +
                "` cannot store a borrowed view inside its payload. "
                "Hint: use `String` for owned text, or keep `Str` as "
                "a local view and pass it directly; a choice payload "
                "must be owned because the choice can be kept after "
                "the borrowed data is gone.",
            "CAT0114");
        return false;
    }
    return true;
}

ResolvedType SemanticAnalyzer::analyzePickScrutinee(
    Expr* scrutinee, std::vector<PickBranch>& branches) {
    using ChoiceRef = std::pair<std::string, const ChoiceInfo*>;
    const auto plain = [this, scrutinee]() {
        return analyzeExpr(scrutinee);
    };
    const std::vector<std::string> bareNames =
        bareCaseNamesInExpectedPosition(scrutinee);
    if (bareNames.empty()) {
        return plain();
    }
    bool shadowed = false;
    IdentExpr* head = bareCaseHead(scrutinee, shadowed);
    if (shadowed) {
        return plain();
    }
    const auto choiceKey = [this](const ChoiceRef& choice) {
        const std::string identity =
            typeCatalog.nominalIdentityFor(choice.first);
        return identity.empty() ? choice.first : identity;
    };
    const auto containsChoice =
        [&choiceKey](const std::vector<ChoiceRef>& choices,
                     const ChoiceRef& choice) {
            return std::any_of(
                choices.begin(), choices.end(),
                [&](const ChoiceRef& seen) {
                    return choiceKey(seen) == choiceKey(choice);
                });
        };

    // The determining patterns: a variant pattern, or a bare
    // branch name some visible choice declares as a case (in
    // a choice pick that name is a variant, never a binding;
    // a name no choice declares is the binding catch-all and
    // determines nothing).
    std::vector<std::string> patternNames;
    for (const auto& branch : branches) {
        const PickPattern* pattern = branch.pattern.get();
        if (!pattern || pattern->kind == PickPatternKind::Wildcard ||
            pattern->kind == PickPatternKind::Tuple) {
            continue;
        }
        if (pattern->kind == PickPatternKind::Binding &&
            bareCaseOwners(pattern->name).empty()) {
            continue;
        }
        if (std::find(patternNames.begin(), patternNames.end(),
                      pattern->name) == patternNames.end()) {
            patternNames.push_back(pattern->name);
        }
    }
    if (patternNames.empty()) {
        // No pattern determines a choice; the case name's
        // uniqueness alone never does, so the ordinary
        // CAT0116 tutor stands.
        return plain();
    }
    std::vector<ChoiceRef> patternChoices;
    for (const auto& choice : visibleBareCaseChoices()) {
        if (std::all_of(patternNames.begin(), patternNames.end(),
                        [&](const std::string& name) {
                            return choice.second->variants.contains(
                                name);
                        })) {
            patternChoices.push_back(choice);
        }
    }

    // The case names at the scrutinee's own result level
    // (the direct head, nested if/pick tails, a generic
    // argument whose parameter type is the return type):
    // their owners narrow the pattern candidates, so
    // `pick level(1) { none { 0 } _ { 1 } }` determines
    // `Signal` although `none` alone is ambiguous.
    std::vector<std::string> resultNames;
    const std::function<void(Expr*)> collectResultNames =
        [&](Expr* expr) {
            if (!expr) {
                return;
            }
            bool innerShadowed = false;
            IdentExpr* innerHead = bareCaseHead(expr, innerShadowed);
            if (innerShadowed) {
                return;
            }
            if (innerHead &&
                !bareCaseOwners(innerHead->name).empty() &&
                (dynamic_cast<IdentExpr*>(expr) ||
                 dynamic_cast<CallExpr*>(expr))) {
                // A generic function named like a case is a
                // call, not a construction, when its signature
                // is generic and the name is a declared
                // function; a payload case has no signature.
                const FunctionSignature* signature =
                    lookupFunctionSignature(innerHead->name);
                if (!signature || !signature->isGeneric()) {
                    if (std::find(resultNames.begin(),
                                  resultNames.end(),
                                  innerHead->name) ==
                        resultNames.end()) {
                        resultNames.push_back(innerHead->name);
                    }
                    return;
                }
            }
            if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
                collectResultNames(
                    blockTailExpr(ifExpr->thenBlock.get()));
                collectResultNames(
                    blockTailExpr(ifExpr->elseBlock.get()));
                return;
            }
            if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
                for (auto& branch : pickExpr->branches) {
                    collectResultNames(
                        blockTailExpr(branch.body.get()));
                }
                return;
            }
            if (auto* call = dynamic_cast<CallExpr*>(expr);
                call && innerHead) {
                const FunctionSignature* signature =
                    lookupFunctionSignature(innerHead->name);
                if (signature && signature->isGeneric() &&
                    signature->returnType.isGeneric) {
                    for (size_t i = 0; i < call->args.size() &&
                                        i < signature->paramTypes.size();
                         ++i) {
                        const ResolvedType& param =
                            signature->paramTypes[i];
                        if (param.isGeneric &&
                            param.name ==
                                signature->returnType.name &&
                            param.viewKind.empty()) {
                            collectResultNames(call->args[i].get());
                        }
                    }
                }
            }
        };
    collectResultNames(scrutinee);

    std::vector<ChoiceRef> scrutineeChoices;
    bool scrutineeConstrains = !resultNames.empty();
    if (scrutineeConstrains) {
        scrutineeChoices = bareCaseOwners(resultNames.front());
        for (size_t i = 1; i < resultNames.size(); ++i) {
            const auto owners = bareCaseOwners(resultNames[i]);
            std::vector<ChoiceRef> narrowed;
            for (const auto& choice : scrutineeChoices) {
                if (containsChoice(owners, choice)) {
                    narrowed.push_back(choice);
                }
            }
            scrutineeChoices = std::move(narrowed);
        }
    }

    std::vector<ChoiceRef> candidates;
    for (const auto& choice : patternChoices) {
        if (!scrutineeConstrains ||
            containsChoice(scrutineeChoices, choice)) {
            candidates.push_back(choice);
        }
    }

    const std::string caseSpelled =
        (resultNames.empty() ? bareNames.front() : resultNames.front()) +
        (dynamic_cast<CallExpr*>(scrutinee) && head &&
                 !resultNames.empty() &&
                 resultNames.front() == head->name
             ? "(...)"
             : "");

    // Analyze the scrutinee once against the candidate
    // choice as its expected type, binding generic type
    // arguments from nested patterns and payload arguments
    // around that analysis. `primary` is false when the
    // candidate is only an anchor for pattern validation
    // (conflicting patterns), whose CAT0108 is the one
    // diagnostic; the outer-form, undetermined-argument,
    // and borrowed-payload reports then stay silent.
    const auto analyzeWithCandidate =
        [&](const ChoiceRef& candidate, bool primary) {
            ResolvedType picked =
                bareCaseChoiceType(candidate.first, candidate.second);
            for (auto& branch : branches) {
                prebindBareCasePattern(picked, branch.pattern.get());
            }
            ResolvedType expected = picked;
            bool outerMismatch = false;
            std::string outerForm;
            if (auto* array = dynamic_cast<ArrayExpr*>(scrutinee)) {
                outerMismatch = true;
                outerForm = array->isVec    ? "a `vec[...]` literal"
                            : array->isSet  ? "a `set(...)` literal"
                            : array->isMap  ? "a `map{...}` literal"
                                            : "an array literal";
                expected = makeOwnedType(array->isVec    ? "Vec"
                                         : array->isSet  ? "Set"
                                         : array->isMap  ? "Map"
                                                         : "Array");
                if (array->isMap) {
                    // Only the side holding the bare case
                    // takes the pattern choice; the other
                    // side keeps its own element type.
                    bool bareInKeys = false;
                    bool bareInValues = false;
                    for (size_t i = 0; i < array->elements.size();
                         ++i) {
                        if (!bareCaseNamesInExpectedPosition(
                                 array->elements[i].get())
                                 .empty()) {
                            (i % 2 == 0 ? bareInKeys
                                        : bareInValues) = true;
                        }
                    }
                    expected.params.push_back(
                        bareInKeys ? picked : makeUnknownType());
                    expected.params.push_back(
                        bareInValues ? picked : makeUnknownType());
                } else {
                    expected.params.push_back(picked);
                }
                if (!array->isMap && !array->isVec &&
                    !array->isSet) {
                    expected.params.push_back(makePlainType(
                        std::to_string(array->elements.size())));
                }
            } else if (auto* call =
                           dynamic_cast<CallExpr*>(scrutinee);
                       call && isAnchorStaticConstructorCall(
                                   call->callee.get())) {
                outerMismatch = true;
                outerForm = "an `Anchor` value";
                expected = makeOwnedType("Anchor");
                expected.params.push_back(picked);
            }
            if (outerMismatch && primary) {
                reportError(
                    scrutinee,
                    "The pick patterns are cases of choice `" +
                        candidate.first + "` (its cases are " +
                        joinNames(candidate.second->variantOrder) +
                        "), but the scrutinee is " + outerForm +
                        ", not a `" + candidate.first +
                        "`. Hint: pick an element or the anchored "
                        "value, or change the patterns to cases of "
                        "the scrutinee's type.",
                    "CAT0101");
            }
            walkBareCaseExpected(expected, scrutinee,
                                 BareCaseWalk::Prebind);
            const size_t errorsBefore = diagnostics.size();
            const ResolvedType actual =
                analyzeExpr(scrutinee, &expected);
            walkBareCaseExpected(expected, scrutinee,
                                 BareCaseWalk::Postbind);
            mergeInferredType(
                expected,
                numeric_literals::normalizeInferredLiteralType(
                    actual));
            walkBareCaseExpected(expected, scrutinee,
                                 BareCaseWalk::Apply);
            picked = outerMismatch ? expected.params.front()
                                   : expected;
            if (primary && !outerMismatch &&
                diagnostics.size() == errorsBefore &&
                !checkInferredBareCaseType(
                    scrutinee, caseSpelled, candidate.first,
                    candidate.second, picked, false)) {
                return makeUnknownType();
            }
            return picked;
        };

    if (candidates.size() == 1) {
        return analyzeWithCandidate(candidates.front(), true);
    }
    if (candidates.size() > 1) {
        // The patterns and the scrutinee together still
        // name two choices; the ordinary ambiguous CAT0116
        // names them both.
        return plain();
    }

    // No choice satisfies both sides.
    if (patternChoices.size() == 1) {
        const ChoiceRef& candidate = patternChoices.front();
        ResolvedType picked =
            bareCaseChoiceType(candidate.first, candidate.second);
        for (auto& branch : branches) {
            prebindBareCasePattern(picked, branch.pattern.get());
        }
        if (head && !resultNames.empty() &&
            resultNames.front() == head->name) {
            // A case-only miss against the pattern choice is
            // the spelling tutor, not a mismatch: `pick none
            // { None { ... } Some(v) { ... } }`.
            std::string exactVariant;
            for (const std::string& variant :
                 candidate.second->variantOrder) {
                if (variant != head->name &&
                    foldedCaseName(variant) ==
                        foldedCaseName(head->name)) {
                    exactVariant = variant;
                    break;
                }
            }
            auto* call = dynamic_cast<CallExpr*>(scrutinee);
            if (!exactVariant.empty()) {
                reportError(
                    scrutinee,
                    "`" + head->name +
                        "` is not a case spelling here; did you mean `" +
                        exactVariant + "`, a case of choice `" +
                        candidate.first +
                        "`? Cases are case-sensitive. Hint: write "
                        "`pick " +
                        exactVariant +
                        (call ? "(...)" : "") +
                        " { ... }`, or annotate the value with `" +
                        spelledChoiceType(candidate.first,
                                          candidate.second) +
                        "` first.",
                    "CAT0116");
                if (call) {
                    const auto templates = substitutedPayloadTemplates(
                        candidate.second, picked, exactVariant);
                    for (size_t i = 0; i < call->args.size(); ++i) {
                        const ResolvedType* payload =
                            i < templates.size() ? &templates[i]
                                                 : nullptr;
                        analyzeExpr(call->args[i].get(), payload);
                    }
                }
                analysisResult.exprTypes[scrutinee] = picked;
                return picked;
            }
            const auto owners = bareCaseOwners(head->name);
            std::string ownerPhrase;
            for (size_t i = 0; i < owners.size(); ++i) {
                if (i != 0) {
                    ownerPhrase +=
                        i + 1 == owners.size() ? " and " : ", ";
                }
                ownerPhrase += "`" + owners[i].first + "`";
            }
            reportError(
                scrutinee,
                "`" + caseSpelled + "` is a case of " +
                    (owners.size() == 1 ? "choice " : "choices ") +
                    ownerPhrase +
                    ", but the pick patterns are cases of choice `" +
                    candidate.first + "` (its cases are " +
                    joinNames(candidate.second->variantOrder) +
                    "). Hint: pick a `" + candidate.first +
                    "` value here, or change the patterns to cases "
                    "of " +
                    ownerPhrase + ".",
                "CAT0101");
            if (call) {
                // Surface the payload arguments' own errors
                // against the case's own payload types; the
                // constructor itself is the mismatch above.
                std::vector<ResolvedType> templates;
                if (owners.size() == 1) {
                    ResolvedType ownerType = bareCaseChoiceType(
                        owners.front().first, owners.front().second);
                    walkBareCaseExpected(ownerType, scrutinee,
                                         BareCaseWalk::Prebind);
                    templates = substitutedPayloadTemplates(
                        owners.front().second, ownerType, head->name);
                }
                for (size_t i = 0; i < call->args.size(); ++i) {
                    const ResolvedType* payload =
                        i < templates.size() ? &templates[i] : nullptr;
                    analyzeExpr(call->args[i].get(), payload);
                }
            }
            analysisResult.exprTypes[scrutinee] = picked;
            return picked;
        }
        if (scrutineeChoices.size() == 1) {
            // Nested scrutinee (`if`/`pick`/generic tails) of
            // another choice than the patterns.
            const ChoiceRef& scrutineeChoice =
                scrutineeChoices.front();
            reportError(
                scrutinee,
                "The scrutinee cases are cases of choice `" +
                    scrutineeChoice.first +
                    "`, but the pick patterns are cases of choice `" +
                    candidate.first + "` (its cases are " +
                    joinNames(candidate.second->variantOrder) +
                    "). Hint: pick a `" + candidate.first +
                    "` value here, or change the patterns to cases "
                    "of `" +
                    scrutineeChoice.first + "`.",
                "CAT0101");
            ResolvedType scrutineeType = bareCaseChoiceType(
                scrutineeChoice.first, scrutineeChoice.second);
            walkBareCaseExpected(scrutineeType, scrutinee,
                                 BareCaseWalk::Prebind);
            analyzeExpr(scrutinee, &scrutineeType);
            walkBareCaseExpected(scrutineeType, scrutinee,
                                 BareCaseWalk::Postbind);
            walkBareCaseExpected(scrutineeType, scrutinee,
                                 BareCaseWalk::Apply);
            return picked;
        }
        return plain();
    }

    if (patternChoices.empty()) {
        // The patterns agree on no choice. Anchor pattern
        // validation on the scrutinee's choice when it is
        // unique, else on the choices the patterns before
        // the conflict agreed on, so the conflicting pattern
        // keeps the ordinary CAT0108 unknown-variant
        // diagnostic naming its own choice.
        std::vector<ChoiceRef> anchor = scrutineeChoices;
        if (anchor.size() != 1) {
            anchor = visibleBareCaseChoices();
            if (scrutineeConstrains) {
                std::vector<ChoiceRef> narrowed;
                for (const auto& choice : anchor) {
                    if (containsChoice(scrutineeChoices, choice)) {
                        narrowed.push_back(choice);
                    }
                }
                if (!narrowed.empty()) {
                    anchor = std::move(narrowed);
                }
            }
            for (const std::string& name : patternNames) {
                const auto owners = bareCaseOwners(name);
                std::vector<ChoiceRef> narrowed;
                for (const auto& choice : anchor) {
                    if (containsChoice(owners, choice)) {
                        narrowed.push_back(choice);
                    }
                }
                if (narrowed.empty()) {
                    break;
                }
                anchor = std::move(narrowed);
            }
        }
        if (!anchor.empty()) {
            return analyzeWithCandidate(anchor.front(), false);
        }
        return plain();
    }

    // The patterns name several choices and the scrutinee
    // case belongs to none of them.
    if (scrutineeChoices.size() == 1) {
        std::string patternPhrase;
        for (size_t i = 0; i < patternChoices.size(); ++i) {
            if (i != 0) {
                patternPhrase +=
                    i + 1 == patternChoices.size() ? " and " : ", ";
            }
            patternPhrase += "`" + patternChoices[i].first + "`";
        }
        reportError(
            scrutinee,
            "`" + caseSpelled + "` is a case of choice `" +
                scrutineeChoices.front().first +
                "`, but the pick patterns are cases of choices " +
                patternPhrase +
                ". Hint: pick a value of one of those choices "
                "here, or change the patterns to cases of `" +
                scrutineeChoices.front().first + "`.",
            "CAT0101");
        ResolvedType scrutineeType = bareCaseChoiceType(
            scrutineeChoices.front().first,
            scrutineeChoices.front().second);
        walkBareCaseExpected(scrutineeType, scrutinee,
                             BareCaseWalk::Prebind);
        analyzeExpr(scrutinee, &scrutineeType);
        walkBareCaseExpected(scrutineeType, scrutinee,
                             BareCaseWalk::Postbind);
        walkBareCaseExpected(scrutineeType, scrutinee,
                             BareCaseWalk::Apply);
        return makeUnknownType();
    }
    return plain();
}

ResolvedType SemanticAnalyzer::analyzeTryOperand(
    Expr* operand, const ResolvedType* declaredOkType,
    bool autoPropagate) {
    const auto plain = [this, operand]() {
        return analyzeExpr(operand);
    };
    if (bareCaseNamesInExpectedPosition(operand).empty()) {
        return plain();
    }
    bool shadowed = false;
    IdentExpr* head = bareCaseHead(operand, shadowed);
    if (shadowed) {
        return plain();
    }
    const bool directHead =
        head && (dynamic_cast<IdentExpr*>(operand) ||
                 dynamic_cast<CallExpr*>(operand));
    if (directHead && head->name != "Ok" && head->name != "Fail" &&
        !bareCaseOwners(head->name).empty()) {
        const auto owners = bareCaseOwners(head->name);
        if (owners.size() != 1) {
            // Ambiguous or unknown name: the ordinary
            // CAT0116 / undefined-name diagnostic stands.
            return plain();
        }
        auto* call = dynamic_cast<CallExpr*>(operand);
        reportError(
            operand,
            "`" + head->name + (call ? "(...)" : "") +
                "` is a case of choice `" + owners.front().first +
                "`, but `try` requires a `Result[T, E]` value. "
                "Hint: construct `Ok(...)` or `Fail(...)` where "
                "the `Result` type is known, or handle the `" +
                owners.front().first + "` value with `pick`.",
            "CAT0101");
        if (call) {
            ResolvedType ownerType = bareCaseChoiceType(
                owners.front().first, owners.front().second);
            walkBareCaseExpected(ownerType, operand,
                                 BareCaseWalk::Prebind);
            const auto templates = substitutedPayloadTemplates(
                owners.front().second, ownerType, head->name);
            for (size_t i = 0; i < call->args.size(); ++i) {
                const ResolvedType* payload =
                    i < templates.size() ? &templates[i] : nullptr;
                analyzeExpr(call->args[i].get(), payload);
            }
        }
        analysisResult.exprTypes[operand] = makeUnknownType();
        return makeUnknownType();
    }
    if (!directHead &&
        !dynamic_cast<IfExpr*>(operand) &&
        !dynamic_cast<PickExpr*>(operand) &&
        !dynamic_cast<CallExpr*>(operand)) {
        return plain();
    }

    // A nested operand (`if`/`pick` tails, a generic
    // argument) whose result-level cases belong to one
    // other choice is one CAT0101 mismatch, like the
    // direct case above, not an unknown-variant error per
    // tail against `Result`.
    if (!directHead || (head->name != "Ok" && head->name != "Fail")) {
        std::vector<std::string> resultNames;
        const std::function<void(Expr*)> collect =
            [&](Expr* expr) {
                if (!expr) {
                    return;
                }
                bool innerShadowed = false;
                IdentExpr* innerHead =
                    bareCaseHead(expr, innerShadowed);
                if (innerShadowed) {
                    return;
                }
                if (innerHead &&
                    !bareCaseOwners(innerHead->name).empty() &&
                    (dynamic_cast<IdentExpr*>(expr) ||
                     dynamic_cast<CallExpr*>(expr))) {
                    const FunctionSignature* signature =
                        lookupFunctionSignature(innerHead->name);
                    if (!signature || !signature->isGeneric()) {
                        if (std::find(resultNames.begin(),
                                      resultNames.end(),
                                      innerHead->name) ==
                            resultNames.end()) {
                            resultNames.push_back(innerHead->name);
                        }
                        return;
                    }
                }
                if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
                    collect(blockTailExpr(ifExpr->thenBlock.get()));
                    collect(blockTailExpr(ifExpr->elseBlock.get()));
                    return;
                }
                if (auto* pickExpr =
                        dynamic_cast<PickExpr*>(expr)) {
                    for (auto& branch : pickExpr->branches) {
                        collect(blockTailExpr(branch.body.get()));
                    }
                    return;
                }
                if (auto* call = dynamic_cast<CallExpr*>(expr);
                    call && innerHead) {
                    const FunctionSignature* signature =
                        lookupFunctionSignature(innerHead->name);
                    if (signature && signature->isGeneric() &&
                        signature->returnType.isGeneric) {
                        for (size_t i = 0;
                             i < call->args.size() &&
                             i < signature->paramTypes.size();
                             ++i) {
                            const ResolvedType& param =
                                signature->paramTypes[i];
                            if (param.isGeneric &&
                                param.name ==
                                    signature->returnType.name &&
                                param.viewKind.empty()) {
                                collect(call->args[i].get());
                            }
                        }
                    }
                }
            };
        collect(operand);
        if (!resultNames.empty()) {
            auto owners = bareCaseOwners(resultNames.front());
            for (size_t i = 1; i < resultNames.size(); ++i) {
                const auto next = bareCaseOwners(resultNames[i]);
                std::vector<std::pair<std::string, const ChoiceInfo*>>
                    narrowed;
                for (const auto& owner : owners) {
                    if (std::any_of(
                            next.begin(), next.end(),
                            [&](const auto& seen) {
                                return seen.first == owner.first;
                            })) {
                        narrowed.push_back(owner);
                    }
                }
                owners = std::move(narrowed);
            }
            if (owners.size() == 1 &&
                owners.front().first != "Result") {
                reportError(
                    operand,
                    "The `try` operand cases are cases of choice `" +
                        owners.front().first +
                        "`, but `try` requires a `Result[T, E]` "
                        "value. Hint: construct `Ok(...)` or "
                        "`Fail(...)` where the `Result` type is "
                        "known, or handle the `" +
                        owners.front().first +
                        "` value with `pick`.",
                    "CAT0101");
                ResolvedType ownerType = bareCaseChoiceType(
                    owners.front().first, owners.front().second);
                walkBareCaseExpected(ownerType, operand,
                                     BareCaseWalk::Prebind);
                analyzeExpr(operand, &ownerType);
                walkBareCaseExpected(ownerType, operand,
                                     BareCaseWalk::Postbind);
                walkBareCaseExpected(ownerType, operand,
                                     BareCaseWalk::Apply);
                return makeUnknownType();
            }
        }
    }

    // `try` itself determines the choice: the operand is a
    // `Result`. Its type arguments come from the declared
    // binding type, the propagated failure type, and the
    // payload arguments, exactly as the pick patterns bind
    // a generic choice's arguments.
    const ChoiceInfo* resultInfo = lookupChoice("Result");
    if (!resultInfo) {
        return plain();
    }
    ResolvedType candidate = bareCaseChoiceType("Result", resultInfo);
    if (declaredOkType && !declaredOkType->isUnknown() &&
        !declaredOkType->isOpaqueExternal() &&
        candidate.params.size() == 2) {
        candidate.params[0] = *declaredOkType;
    }
    if (autoPropagate && currentSignature &&
        currentSignature->returnType.name == "Result" &&
        currentSignature->returnType.params.size() == 2 &&
        !currentSignature->returnType.params[1].isUnknown() &&
        candidate.params.size() == 2) {
        candidate.params[1] = currentSignature->returnType.params[1];
    }
    walkBareCaseExpected(candidate, operand, BareCaseWalk::Prebind);
    const size_t errorsBefore = diagnostics.size();
    const ResolvedType actual = analyzeExpr(operand, &candidate);
    walkBareCaseExpected(candidate, operand, BareCaseWalk::Postbind);
    mergeInferredType(
        candidate,
        numeric_literals::normalizeInferredLiteralType(actual));
    walkBareCaseExpected(candidate, operand, BareCaseWalk::Apply);
    if (diagnostics.size() == errorsBefore) {
        const std::string caseSpelled =
            directHead
                ? head->name +
                      (dynamic_cast<CallExpr*>(operand) ? "(...)" : "")
                : std::string("Ok(...)");
        if (!checkInferredBareCaseType(operand, caseSpelled, "Result",
                                       resultInfo, candidate,
                                       true)) {
            return makeUnknownType();
        }
    }
    return candidate;
}

// Bare-case context determination. The rule is the same one
// the annotation, sibling, generic, collection, scrutinee,
// and try forms follow: a bare case is constructed where its
// expected type is already determined. Here the determining
// context is the construct around the case -- a method
// receiver is selected by the method (its existence, arity,
// argument types, bounds, and the expected result), the left
// operand of `is` by the variant tag, a closure result by
// the expected `fn` type or a sibling return, a comparison
// operand by the other operand's `Equal`, and a print or
// f-string operand by `Show`. Candidate generation below is
// pure: it enumerates the types the construct could have
// (the choices declaring its cases, with generic leaves
// bound from payloads and concrete subexpressions), the
// context filters that set, and the expression is then
// analyzed exactly once against the one determined type --
// the ordinary expected-type construction path, so lowering
// sees nothing new. The case name's uniqueness alone never
// determines a candidate: a container literal's element is
// only determined when the method's arguments, bounds, or
// expected result constrain that element, never by a
// `len()` that every element type would satisfy.

namespace {

ResolvedType peelRefType(ResolvedType type) {
    type.viewKind.clear();
    type.viewScope.clear();
    type.scopeName.clear();
    if (type.category == TypeCategory::View) {
        type.category = TypeCategory::Owned;
    }
    return type;
}

bool typeHasUnknownLeaf(const ResolvedType& type) {
    return inferredTypeHasUnknownLeaf(type);
}

std::vector<std::string> unknownLeafNames(
    const ResolvedType& type) {
    std::vector<std::string> names;
    const std::function<void(const ResolvedType&)> walk =
        [&](const ResolvedType& node) {
            if (node.isUnknown()) {
                const std::string name =
                    node.name.empty() ? "T" : node.name;
                if (std::find(names.begin(), names.end(), name) ==
                    names.end()) {
                    names.push_back(name);
                }
                return;
            }
            for (const ResolvedType& param : node.params) {
                walk(param);
            }
        };
    walk(type);
    return names;
}

// Merge two candidate types for the same construct position:
// unknown leaves fill from the other side, a numeric literal
// adapts to the concrete numeric type, and any concrete
// disagreement (name, nominal identity, view kind, generic
// parameter) makes the pair incompatible.
std::optional<ResolvedType> mergeCandidateTypes(
    const ResolvedType& left, const ResolvedType& right) {
    if (left.isUnknown()) {
        return right;
    }
    if (right.isUnknown()) {
        return left;
    }
    if (numeric_literals::isNumericLiteralType(left) &&
        numeric_literals::isConcreteNumericType(right)) {
        return right;
    }
    if (numeric_literals::isNumericLiteralType(right) &&
        numeric_literals::isConcreteNumericType(left)) {
        return left;
    }
    if (left.isGeneric || right.isGeneric) {
        if (left.isGeneric && right.isGeneric &&
            left.name == right.name &&
            left.viewKind == right.viewKind) {
            return left;
        }
        // A generic parameter of the enclosing definition is
        // a concrete type there; it merges only with itself.
        return std::nullopt;
    }
    if (left.name != right.name ||
        left.params.size() != right.params.size() ||
        left.viewKind != right.viewKind ||
        (!left.nominalIdentity.empty() &&
         !right.nominalIdentity.empty() &&
         left.nominalIdentity != right.nominalIdentity)) {
        return std::nullopt;
    }
    ResolvedType merged = left;
    if (merged.nominalIdentity.empty()) {
        merged.nominalIdentity = right.nominalIdentity;
    }
    if (merged.category == TypeCategory::Unknown) {
        merged.category = right.category;
    }
    for (size_t i = 0; i < left.params.size(); ++i) {
        const auto param =
            mergeCandidateTypes(left.params[i], right.params[i]);
        if (!param.has_value()) {
            return std::nullopt;
        }
        merged.params[i] = *param;
    }
    return merged;
}

std::vector<ResolvedType> distinctCandidateTypes(
    std::vector<ResolvedType> candidates) {
    std::vector<ResolvedType> distinct;
    for (ResolvedType& candidate : candidates) {
        bool merged = false;
        for (ResolvedType& seen : distinct) {
            if (sameType(seen, candidate) &&
                seen.nominalIdentity == candidate.nominalIdentity &&
                seen.viewKind == candidate.viewKind) {
                merged = true;
                break;
            }
        }
        if (!merged) {
            distinct.push_back(std::move(candidate));
        }
    }
    return distinct;
}

// Intersection of option sets for one position: every
// position in a construct (branch tails, collection
// elements) must agree on one type, unknown leaves filling
// from the positions that bind them.
std::vector<ResolvedType> intersectCandidateOptions(
    const std::vector<std::vector<ResolvedType>>& optionSets) {
    std::vector<ResolvedType> current;
    bool first = true;
    for (const auto& options : optionSets) {
        if (options.empty()) {
            continue;
        }
        if (first) {
            current = options;
            first = false;
            continue;
        }
        std::vector<ResolvedType> next;
        for (const ResolvedType& have : current) {
            for (const ResolvedType& option : options) {
                if (const auto merged =
                        mergeCandidateTypes(have, option)) {
                    next.push_back(*merged);
                }
            }
        }
        current = distinctCandidateTypes(std::move(next));
        if (current.empty()) {
            break;
        }
    }
    return distinctCandidateTypes(std::move(current));
}

void extractUnknownBindings(
    const ResolvedType& pattern, const ResolvedType& filled,
    std::unordered_map<std::string, ResolvedType>& bindings) {
    if (pattern.isUnknown()) {
        if (!pattern.name.empty() && !filled.isUnknown()) {
            const auto it = bindings.find(pattern.name);
            if (it == bindings.end()) {
                bindings[pattern.name] = peelRefType(filled);
            } else if (const auto merged =
                           mergeCandidateTypes(it->second, filled)) {
                it->second = peelRefType(*merged);
            }
        }
        return;
    }
    if (pattern.params.size() != filled.params.size() ||
        pattern.name != filled.name) {
        return;
    }
    for (size_t i = 0; i < pattern.params.size(); ++i) {
        extractUnknownBindings(pattern.params[i],
                               filled.params[i], bindings);
    }
}

ResolvedType applyUnknownBindings(
    ResolvedType type,
    const std::unordered_map<std::string, ResolvedType>&
        bindings) {
    if (type.isUnknown()) {
        const auto it = bindings.find(type.name);
        return it == bindings.end() ? type : it->second;
    }
    for (ResolvedType& param : type.params) {
        param = applyUnknownBindings(param, bindings);
    }
    return type;
}

bool typeContainsSubterm(const ResolvedType& type,
                         const ResolvedType& subterm) {
    if (sameType(peelRefType(type), peelRefType(subterm)) &&
        type.nominalIdentity == subterm.nominalIdentity) {
        return true;
    }
    return std::any_of(
        type.params.begin(), type.params.end(),
        [&](const ResolvedType& param) {
            return typeContainsSubterm(param, subterm);
        });
}

std::string candidateListPhrase(
    const std::vector<ResolvedType>& candidates) {
    std::string phrase;
    for (size_t i = 0; i < candidates.size(); ++i) {
        if (i != 0) {
            phrase += i + 1 == candidates.size() ? " and " : ", ";
        }
        phrase += "`" + candidates[i].describeDiagnostic() + "`";
    }
    return phrase;
}

std::string bareConstructSpelling(Expr* expr) {
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        return ident->name;
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (auto* ident =
                dynamic_cast<IdentExpr*>(call->callee.get())) {
            return ident->name + "(...)";
        }
    }
    return "";
}

} // namespace

void SemanticAnalyzer::collectClosureResultExprs(
    ClosureExpr* closure, std::vector<Expr*>& out) {
    if (!closure) {
        return;
    }
    if (closure->bodyExpr) {
        out.push_back(closure->bodyExpr.get());
        return;
    }
    // Explicit returns anywhere in the body block -- including
    // inside an `if`/`pick` expression statement or nested in
    // another expression's branch block -- plus the block
    // tail. Nested closures keep their own returns and are
    // never descended into.
    std::function<void(BlockStmt*)> walkBlock;
    std::function<void(Expr*)> walkExpr;
    walkExpr = [&](Expr* expr) {
        if (!expr || dynamic_cast<ClosureExpr*>(expr)) {
            return;
        }
        if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
            walkExpr(ifExpr->condition.get());
            walkBlock(ifExpr->thenBlock.get());
            walkBlock(ifExpr->elseBlock.get());
        } else if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
            walkExpr(pickExpr->value.get());
            for (auto& branch : pickExpr->branches) {
                walkBlock(branch.body.get());
            }
        } else if (auto* call = dynamic_cast<CallExpr*>(expr)) {
            walkExpr(call->callee.get());
            for (auto& arg : call->args) {
                walkExpr(arg.get());
            }
        } else if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
            walkExpr(member->object.get());
        } else if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
            walkExpr(index->object.get());
            walkExpr(index->index.get());
        } else if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
            walkExpr(binary->left.get());
            walkExpr(binary->right.get());
        } else if (auto* unary = dynamic_cast<UnaryExpr*>(expr)) {
            walkExpr(unary->operand.get());
        } else if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
            walkExpr(borrow->target.get());
        } else if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
            for (auto& element : tuple->elements) {
                walkExpr(element.get());
            }
        } else if (auto* array = dynamic_cast<ArrayExpr*>(expr)) {
            for (auto& element : array->elements) {
                walkExpr(element.get());
            }
        } else if (auto* shape = dynamic_cast<ShapeInitExpr*>(expr)) {
            for (auto& field : shape->fields) {
                walkExpr(field.value.get());
            }
        } else if (auto* fstring = dynamic_cast<FStringExpr*>(expr)) {
            for (auto& part : fstring->parts) {
                walkExpr(part.expr.get());
            }
        }
    };
    walkBlock = [&](BlockStmt* block) {
        if (!block) {
            return;
        }
        for (auto& stmt : block->statements) {
            if (auto* returnStmt =
                    dynamic_cast<ReturnStmt*>(stmt.get())) {
                if (returnStmt->value) {
                    out.push_back(returnStmt->value.get());
                    walkExpr(returnStmt->value.get());
                }
            } else if (auto* ifStmt =
                           dynamic_cast<IfStmt*>(stmt.get())) {
                walkExpr(ifStmt->condition.get());
                walkBlock(ifStmt->thenBlock.get());
                walkBlock(ifStmt->elseBlock.get());
            } else if (auto* loop =
                           dynamic_cast<LoopStmt*>(stmt.get())) {
                walkExpr(loop->condition.get());
                walkBlock(loop->body.get());
            } else if (auto* scan =
                           dynamic_cast<ScanStmt*>(stmt.get())) {
                walkExpr(scan->iterable.get());
                walkBlock(scan->body.get());
            } else if (auto* pick =
                           dynamic_cast<PickStmt*>(stmt.get())) {
                walkExpr(pick->value.get());
                for (auto& branch : pick->branches) {
                    walkBlock(branch.body.get());
                }
            } else if (auto* nested =
                           dynamic_cast<BlockStmt*>(stmt.get())) {
                walkBlock(nested);
            } else if (auto* scope =
                           dynamic_cast<ScopeStmt*>(stmt.get())) {
                walkBlock(scope->body.get());
            } else if (auto* raw =
                           dynamic_cast<RawStmt*>(stmt.get())) {
                walkBlock(raw->body.get());
            } else if (auto* tryStmt =
                           dynamic_cast<TryStmt*>(stmt.get())) {
                walkExpr(tryStmt->expr.get());
                walkBlock(tryStmt->failBlock.get());
            } else if (auto* bind =
                           dynamic_cast<BindingStmt*>(stmt.get())) {
                walkExpr(bind->value.get());
            } else if (auto* assign =
                           dynamic_cast<AssignStmt*>(stmt.get())) {
                walkExpr(assign->target.get());
                walkExpr(assign->value.get());
            } else if (auto* exprStmt =
                           dynamic_cast<ExprStmt*>(stmt.get())) {
                walkExpr(exprStmt->expr.get());
            }
        }
    };
    walkBlock(closure->bodyBlock.get());
    if (Expr* tail = blockTailExpr(closure->bodyBlock.get())) {
        if (std::find(out.begin(), out.end(), tail) == out.end()) {
            out.push_back(tail);
        }
    }
}

bool SemanticAnalyzer::bareCaseExprShadowed(Expr* expr) const {
    bool shadowed = false;
    bareCaseHead(expr, shadowed);
    return shadowed;
}

std::optional<ResolvedType> SemanticAnalyzer::peekBareCaseExprType(
    Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }
    // A construct whose candidates already collapse to one
    // fully determined type peeks as that type. Peeking only
    // filters candidates and binds generic leaves; the final
    // analysis against the determined type validates the
    // expression itself, so a peek can never accept a value
    // the context did not select.
    if (!bareCaseNamesInExpectedPosition(expr).empty() &&
        !bareCaseExprShadowed(expr)) {
        const std::vector<ResolvedType> candidates =
            bareCaseConstructCandidates(expr);
        if (candidates.size() == 1 &&
            !typeHasUnknownLeaf(candidates.front())) {
            return candidates.front();
        }
    }
    if (dynamic_cast<BoolExpr*>(expr)) {
        return makePlainType("Bool");
    }
    if (dynamic_cast<CharExpr*>(expr)) {
        return makePlainType("Char");
    }
    if (auto* intExpr = dynamic_cast<IntExpr*>(expr)) {
        const auto literal =
            numeric_literals::parseIntegerLiteralText(intExpr->value);
        if (!literal.suffix.empty()) {
            return numeric_literals::resolveNumericLiteralSuffixType(
                literal.suffix);
        }
        return numeric_literals::makeIntegerLiteralType();
    }
    if (auto* floatExpr = dynamic_cast<FloatExpr*>(expr)) {
        const auto literal =
            numeric_literals::splitNumericLiteralText(floatExpr->value);
        if (!literal.suffix.empty()) {
            return numeric_literals::resolveNumericLiteralSuffixType(
                literal.suffix);
        }
        return numeric_literals::makeFloatLiteralType();
    }
    if (dynamic_cast<StringExpr*>(expr)) {
        return makeStrViewType();
    }
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const auto sym = lookupSymbol(ident->name);
        if (sym && sym->kind == SymbolKind::Variable) {
            return sym->type;
        }
        return std::nullopt;
    }
    if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        if (binary->op == "is" || binary->op == "==" ||
            binary->op == "!=" || binary->op == "<" ||
            binary->op == "<=" || binary->op == ">" ||
            binary->op == ">=" || binary->op == "and" ||
            binary->op == "or" || binary->op == "in") {
            return makePlainType("Bool");
        }
        if (binary->op == ".." || binary->op == "..=") {
            const auto left = peekBareCaseExprType(binary->left.get());
            if (left.has_value()) {
                ResolvedType range = makePlainType("Range");
                range.params.push_back(
                    numeric_literals::normalizeInferredLiteralType(
                        *left));
                return range;
            }
            return std::nullopt;
        }
        const auto left = peekBareCaseExprType(binary->left.get());
        if (left.has_value() && !left->isGeneric) {
            const std::string method = binary->op == "+"   ? "add"
                                       : binary->op == "-" ? "sub"
                                       : binary->op == "*" ? "mul"
                                       : binary->op == "/" ? "div"
                                                           : "";
            if (!method.empty()) {
                if (const auto signature = lookupMethodSignature(
                        peelRefType(*left), method, 1)) {
                    return signature->function.returnType;
                }
            }
            if (numeric_literals::isConcreteNumericType(*left) ||
                numeric_literals::isNumericLiteralType(*left)) {
                return left;
            }
        }
        return std::nullopt;
    }
    if (auto* unary = dynamic_cast<UnaryExpr*>(expr)) {
        if (unary->op == "not") {
            return makePlainType("Bool");
        }
        return peekBareCaseExprType(unary->operand.get());
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        const auto target = peekBareCaseExprType(borrow->target.get());
        if (!target.has_value()) {
            return std::nullopt;
        }
        return asViewType(peelRefType(*target),
                          borrow->isMutable ? "ref mut" : "ref");
    }
    if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
        if (tuple->elements.empty()) {
            return makePlainType("Unit");
        }
        ResolvedType type;
        type.name = "Tuple";
        type.category = TypeCategory::Plain;
        for (auto& element : tuple->elements) {
            const auto elementType =
                peekBareCaseExprType(element.get());
            if (!elementType.has_value()) {
                return std::nullopt;
            }
            type.params.push_back(
                numeric_literals::normalizeInferredLiteralType(
                    *elementType));
        }
        return type;
    }
    if (auto* shape = dynamic_cast<ShapeInitExpr*>(expr)) {
        const ShapeInfo* info = lookupShape(shape->name);
        if (!info) {
            return std::nullopt;
        }
        ResolvedType type = makeOwnedType(shape->name);
        type.nominalIdentity =
            typeCatalog.nominalIdentityFor(shape->name);
        for (const std::string& param : info->typeParams) {
            type.params.push_back(makeUnknownType(param));
        }
        for (auto& field : shape->fields) {
            const auto fieldIt = info->fields.find(field.name);
            if (fieldIt == info->fields.end()) {
                continue;
            }
            if (const auto valueType =
                    peekBareCaseExprType(field.value.get())) {
                ResolvedType filled = fieldIt->second;
                mergeInferredType(filled, *valueType);
                std::unordered_map<std::string, ResolvedType>
                    bindings;
                extractUnknownBindings(fieldIt->second, filled,
                                       bindings);
                type = applyUnknownBindings(type, bindings);
            }
        }
        return type;
    }
    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        const auto object = peekBareCaseExprType(member->object.get());
        if (!object.has_value()) {
            return std::nullopt;
        }
        const ResolvedType base = peelRefType(*object);
        if (base.name == "Tuple") {
            const auto index =
                parseTupleProjectionIndex(member->member);
            if (index.has_value() && *index < base.params.size()) {
                return adaptMemberType(*object, base.params[*index]);
            }
            return std::nullopt;
        }
        if (const ShapeInfo* info = lookupShapeForType(base);
            info && info->fields.contains(member->member)) {
            std::unordered_map<std::string, ResolvedType> bindings;
            for (size_t i = 0; i < info->typeParams.size() &&
                                i < base.params.size();
                 ++i) {
                bindings[info->typeParams[i]] = base.params[i];
            }
            ResolvedType fieldType = substituteType(
                info->fields.at(member->member), bindings);
            return adaptMemberType(*object, fieldType);
        }
        return std::nullopt;
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        const auto object = peekBareCaseExprType(index->object.get());
        if (!object.has_value() || object->params.empty()) {
            return std::nullopt;
        }
        if (object->name == "Vec" || object->name == "Array" ||
            object->name == "Span") {
            return object->params.front();
        }
        return std::nullopt;
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (auto* member =
                dynamic_cast<MemberExpr*>(call->callee.get())) {
            const auto receiver =
                peekBareCaseExprType(member->object.get());
            if (receiver.has_value()) {
                if (const auto signature = lookupMethodSignature(
                        peelRefType(*receiver), member->member,
                        call->args.size())) {
                    return signature->function.returnType;
                }
            }
            const std::vector<ResolvedType> candidates =
                bareCaseConstructCandidates(expr);
            if (candidates.size() == 1 &&
                !typeHasUnknownLeaf(candidates.front())) {
                return candidates.front();
            }
            return std::nullopt;
        }
        if (auto* ident =
                dynamic_cast<IdentExpr*>(call->callee.get())) {
            const auto sym = lookupSymbol(ident->name);
            if (sym && sym->kind == SymbolKind::Variable &&
                sym->type.name == "Fn" && !sym->type.params.empty()) {
                return sym->type.params.back();
            }
            const FunctionSignature* signature =
                lookupFunctionSignature(ident->name);
            if (signature && !signature->isGeneric()) {
                return signature->returnType;
            }
            const std::vector<ResolvedType> candidates =
                bareCaseConstructCandidates(expr);
            if (candidates.size() == 1 &&
                !typeHasUnknownLeaf(candidates.front())) {
                return candidates.front();
            }
        }
        if (dynamic_cast<ClosureExpr*>(call->callee.get())) {
            const std::vector<ResolvedType> candidates =
                bareCaseConstructCandidates(expr);
            if (candidates.size() == 1 &&
                !typeHasUnknownLeaf(candidates.front())) {
                return candidates.front();
            }
        }
        return std::nullopt;
    }
    if (dynamic_cast<FStringExpr*>(expr)) {
        return makeOwnedType("String");
    }
    return std::nullopt;
}

std::vector<ResolvedType>
SemanticAnalyzer::bareCaseConstructCandidates(Expr* expr) const {
    // Recursion and combination caps: candidate generation is
    // a filter, never a proof, so bailing out to plain
    // analysis on a pathological nest is always sound.
    static thread_local int depth = 0;
    if (!expr || depth > 64) {
        return {};
    }
    struct DepthGuard {
        int& depth;
        ~DepthGuard() { --depth; }
    };
    ++depth;
    DepthGuard guard{depth};

    const auto optionsFor = [this](Expr* node) {
        std::vector<ResolvedType> options;
        if (!node) {
            return options;
        }
        if (!bareCaseNamesInExpectedPosition(node).empty() &&
            !bareCaseExprShadowed(node)) {
            options = bareCaseConstructCandidates(node);
            if (!options.empty()) {
                return options;
            }
        }
        if (const auto peek = peekBareCaseExprType(node)) {
            options.push_back(*peek);
        }
        return options;
    };
    const std::function<ResolvedType(const ResolvedType&)>
        normalizeCandidate =
            [&normalizeCandidate](const ResolvedType& raw) {
                ResolvedType type =
                    numeric_literals::normalizeInferredLiteralType(raw);
                for (ResolvedType& param : type.params) {
                    param = normalizeCandidate(param);
                }
                return type;
            };
    const auto capOptions =
        [&normalizeCandidate](std::vector<ResolvedType> options) {
            for (ResolvedType& option : options) {
                option = normalizeCandidate(option);
            }
            options = distinctCandidateTypes(std::move(options));
            if (options.size() > 64) {
                options.clear();
            }
            return options;
        };

    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        if (bareCaseExprShadowed(expr)) {
            return {};
        }
        std::vector<ResolvedType> candidates;
        for (const auto& [name, info] : bareCaseOwners(ident->name)) {
            candidates.push_back(bareCaseChoiceType(name, info));
        }
        return capOptions(std::move(candidates));
    }

    if (auto* closure = dynamic_cast<ClosureExpr*>(expr)) {
        std::vector<ResolvedType> paramTypes;
        for (const auto& param : closure->params) {
            if (param.type) {
                // resolveTypeNode is non-const (it reports);
                // an annotated parameter type is read through
                // the type catalog spelling instead: only a
                // plain named type peeks soundly here, every
                // other spelling stays an unknown leaf the
                // expected `fn` type or the final analysis
                // resolves.
                ResolvedType type =
                    makeUnknownType(param.name);
                if (param.type->params.empty() &&
                    !param.type->isTuple &&
                    !param.type->isFnType &&
                    param.type->viewKind.empty()) {
                    type = makePlainType(param.type->name);
                    type.nominalIdentity =
                        typeCatalog.nominalIdentityFor(
                            param.type->name);
                    if (lookupChoice(param.type->name) ||
                        lookupShape(param.type->name)) {
                        type.category = TypeCategory::Owned;
                    }
                }
                paramTypes.push_back(type);
            } else {
                paramTypes.push_back(makeUnknownType(param.name));
            }
        }
        std::vector<Expr*> results;
        collectClosureResultExprs(closure, results);
        std::vector<std::vector<ResolvedType>> resultOptions;
        for (Expr* result : results) {
            // A result reading a closure parameter peeks as
            // that parameter's annotated type.
            if (auto* resultIdent =
                    dynamic_cast<IdentExpr*>(result)) {
                bool isParam = false;
                for (size_t i = 0; i < closure->params.size();
                     ++i) {
                    if (closure->params[i].name ==
                        resultIdent->name) {
                        resultOptions.push_back({paramTypes[i]});
                        isParam = true;
                        break;
                    }
                }
                if (isParam) {
                    continue;
                }
            }
            resultOptions.push_back(optionsFor(result));
        }
        std::vector<ResolvedType> returns =
            intersectCandidateOptions(resultOptions);
        if (returns.empty()) {
            returns.push_back(makeUnknownType());
        }
        std::vector<ResolvedType> candidates;
        for (const ResolvedType& returnType : returns) {
            ResolvedType type;
            type.name = "Fn";
            type.category = TypeCategory::Plain;
            type.params = paramTypes;
            type.params.push_back(returnType);
            candidates.push_back(type);
        }
        return capOptions(std::move(candidates));
    }

    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (isAnchorStaticConstructorCall(call->callee.get())) {
            std::vector<ResolvedType> candidates;
            if (call->args.size() == 1) {
                for (const ResolvedType& payload :
                     optionsFor(call->args.front().get())) {
                    ResolvedType type = makeOwnedType("Anchor");
                    type.params.push_back(peelRefType(payload));
                    candidates.push_back(type);
                }
            }
            return capOptions(std::move(candidates));
        }
        if (auto* member =
                dynamic_cast<MemberExpr*>(call->callee.get())) {
            // A method call construct: the return types of
            // the method on each receiver candidate (or the
            // peeked receiver), with generic leaves bound
            // from the arguments. Arity and argument
            // agreement are viability questions for the
            // context filter, not for generation.
            std::vector<ResolvedType> receivers =
                optionsFor(member->object.get());
            std::vector<ResolvedType> candidates;
            for (const ResolvedType& receiver : receivers) {
                const auto signature = lookupMethodSignature(
                    peelRefType(receiver), member->member,
                    call->args.size());
                if (!signature.has_value()) {
                    continue;
                }
                ResolvedType updated = receiver;
                for (size_t i = 0;
                     i < call->args.size() &&
                     i < signature->function.paramTypes.size();
                     ++i) {
                    for (const ResolvedType& option :
                         optionsFor(call->args[i].get())) {
                        ResolvedType filled =
                            signature->function.paramTypes[i];
                        ResolvedType adapted = option;
                        adapted.viewKind = filled.viewKind;
                        mergeInferredType(filled, adapted);
                        std::unordered_map<std::string,
                                           ResolvedType>
                            bindings;
                        extractUnknownBindings(
                            signature->function.paramTypes[i],
                            filled, bindings);
                        updated = applyUnknownBindings(updated,
                                                       bindings);
                        break;
                    }
                }
                ResolvedType returnType =
                    signature->function.returnType;
                std::unordered_map<std::string, ResolvedType>
                    bindings;
                extractUnknownBindings(receiver, updated, bindings);
                returnType =
                    applyUnknownBindings(returnType, bindings);
                candidates.push_back(returnType);
            }
            return capOptions(std::move(candidates));
        }
        auto* calleeIdent =
            dynamic_cast<IdentExpr*>(call->callee.get());
        if (calleeIdent && !bareCaseExprShadowed(expr) &&
            !bareCaseOwners(calleeIdent->name).empty() &&
            !lookupFunctionSignature(calleeIdent->name)) {
            std::vector<ResolvedType> candidates;
            for (const auto& [name, info] :
                 bareCaseOwners(calleeIdent->name)) {
                ResolvedType base = bareCaseChoiceType(name, info);
                const auto templates = substitutedPayloadTemplates(
                    info, base, calleeIdent->name);
                std::vector<ResolvedType> combos{base};
                for (size_t i = 0; i < call->args.size() &&
                                    i < templates.size();
                     ++i) {
                    const std::vector<ResolvedType> options =
                        optionsFor(call->args[i].get());
                    if (options.empty()) {
                        continue;
                    }
                    std::vector<ResolvedType> next;
                    for (const ResolvedType& combo : combos) {
                        for (const ResolvedType& option : options) {
                            ResolvedType filled = templates[i];
                            mergeInferredType(filled, option);
                            std::unordered_map<std::string,
                                               ResolvedType>
                                bindings;
                            extractUnknownBindings(
                                templates[i], filled, bindings);
                            next.push_back(applyUnknownBindings(
                                combo, bindings));
                        }
                    }
                    combos = capOptions(std::move(next));
                    if (combos.empty()) {
                        break;
                    }
                }
                candidates.insert(candidates.end(), combos.begin(),
                                  combos.end());
            }
            return capOptions(std::move(candidates));
        }
        if (calleeIdent) {
            const FunctionSignature* signature =
                lookupFunctionSignature(calleeIdent->name);
            if (signature && signature->isGeneric()) {
                if (!call->typeArgs.empty()) {
                    // Explicit type arguments already determine
                    // the argument positions in plain analysis.
                    return {};
                }
                std::vector<std::unordered_map<std::string,
                                               ResolvedType>>
                    combos{{}};
                for (size_t i = 0; i < call->args.size() &&
                                    i < signature->paramTypes.size();
                     ++i) {
                    const std::vector<ResolvedType> options =
                        optionsFor(call->args[i].get());
                    if (options.empty()) {
                        continue;
                    }
                    std::vector<std::unordered_map<
                        std::string, ResolvedType>>
                        next;
                    for (const auto& combo : combos) {
                        for (const ResolvedType& option : options) {
                            auto bindings = combo;
                            const std::function<bool(
                                const ResolvedType&,
                                const ResolvedType&)>
                                bind = [&](const ResolvedType& pattern,
                                           const ResolvedType& actual) {
                                    if (pattern.isGeneric) {
                                        const auto it =
                                            bindings.find(pattern.name);
                                        if (it == bindings.end()) {
                                            bindings[pattern.name] =
                                                peelRefType(actual);
                                            return true;
                                        }
                                        const auto merged =
                                            mergeCandidateTypes(
                                                it->second, actual);
                                        if (!merged.has_value()) {
                                            return false;
                                        }
                                        it->second = *merged;
                                        return true;
                                    }
                                    if (pattern.params.size() !=
                                        actual.params.size()) {
                                        return true;
                                    }
                                    for (size_t j = 0;
                                         j < pattern.params.size();
                                         ++j) {
                                        if (!bind(pattern.params[j],
                                                  actual.params[j])) {
                                            return false;
                                        }
                                    }
                                    return true;
                                };
                            if (bind(signature->paramTypes[i],
                                     option)) {
                                next.push_back(bindings);
                            }
                        }
                    }
                    combos = std::move(next);
                    if (combos.empty() || combos.size() > 64) {
                        return {};
                    }
                }
                std::vector<ResolvedType> candidates;
                for (const auto& bindings : combos) {
                    candidates.push_back(substituteType(
                        signature->returnType, bindings));
                }
                return capOptions(std::move(candidates));
            }
            if (signature) {
                return {signature->returnType};
            }
            const auto sym = lookupSymbol(calleeIdent->name);
            if (sym && sym->kind == SymbolKind::Variable &&
                sym->type.name == "Fn" &&
                !sym->type.params.empty()) {
                return {sym->type.params.back()};
            }
            return {};
        }
        if (auto* closure =
                dynamic_cast<ClosureExpr*>(call->callee.get())) {
            std::vector<ResolvedType> candidates;
            for (const ResolvedType& fnType :
                 bareCaseConstructCandidates(closure)) {
                if (fnType.name == "Fn" && !fnType.params.empty()) {
                    ResolvedType returnType = fnType.params.back();
                    std::unordered_map<std::string, ResolvedType>
                        bindings;
                    for (size_t i = 0;
                         i < call->args.size() &&
                         i + 1 < fnType.params.size();
                         ++i) {
                        if (const auto peek = peekBareCaseExprType(
                                call->args[i].get())) {
                            extractUnknownBindings(
                                fnType.params[i], *peek, bindings);
                        }
                    }
                    candidates.push_back(
                        applyUnknownBindings(returnType, bindings));
                }
            }
            return capOptions(std::move(candidates));
        }
        const auto calleePeek =
            peekBareCaseExprType(call->callee.get());
        if (calleePeek.has_value() && calleePeek->name == "Fn" &&
            !calleePeek->params.empty()) {
            return {calleePeek->params.back()};
        }
        return {};
    }

    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        std::vector<std::vector<ResolvedType>> tails;
        if (Expr* tail = blockTailExpr(ifExpr->thenBlock.get())) {
            tails.push_back(optionsFor(tail));
        }
        if (Expr* tail = blockTailExpr(ifExpr->elseBlock.get())) {
            tails.push_back(optionsFor(tail));
        }
        return capOptions(intersectCandidateOptions(tails));
    }
    if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        std::vector<std::vector<ResolvedType>> tails;
        for (auto& branch : pickExpr->branches) {
            if (Expr* tail = blockTailExpr(branch.body.get())) {
                tails.push_back(optionsFor(tail));
            }
        }
        return capOptions(intersectCandidateOptions(tails));
    }
    if (auto* array = dynamic_cast<ArrayExpr*>(expr)) {
        const std::string collectionName =
            array->isVec    ? "Vec"
            : array->isSet  ? "Set"
            : array->isMap  ? "Map"
                            : "Array";
        if (array->isMap) {
            std::vector<std::vector<ResolvedType>> keys;
            std::vector<std::vector<ResolvedType>> values;
            for (size_t i = 0; i < array->elements.size(); ++i) {
                (i % 2 == 0 ? keys : values)
                    .push_back(optionsFor(array->elements[i].get()));
            }
            const std::vector<ResolvedType> keyTypes =
                intersectCandidateOptions(keys);
            const std::vector<ResolvedType> valueTypes =
                intersectCandidateOptions(values);
            std::vector<ResolvedType> candidates;
            for (const ResolvedType& key : keyTypes) {
                for (const ResolvedType& value : valueTypes) {
                    ResolvedType type = makeOwnedType("Map");
                    type.params.push_back(peelRefType(
                        numeric_literals::
                            normalizeInferredLiteralType(key)));
                    type.params.push_back(peelRefType(
                        numeric_literals::
                            normalizeInferredLiteralType(value)));
                    candidates.push_back(type);
                }
            }
            if (candidates.empty() && array->elements.empty()) {
                ResolvedType type = makeOwnedType("Map");
                type.params.push_back(makeUnknownType("K"));
                type.params.push_back(makeUnknownType("V"));
                candidates.push_back(type);
            }
            return capOptions(std::move(candidates));
        }
        std::vector<std::vector<ResolvedType>> elements;
        for (auto& element : array->elements) {
            elements.push_back(optionsFor(element.get()));
        }
        std::vector<ResolvedType> candidates;
        for (const ResolvedType& element :
             intersectCandidateOptions(elements)) {
            ResolvedType type = makeOwnedType(collectionName);
            type.params.push_back(peelRefType(
                numeric_literals::normalizeInferredLiteralType(
                    element)));
            if (collectionName == "Array") {
                type.params.push_back(makePlainType(
                    std::to_string(array->elements.size())));
            }
            candidates.push_back(type);
        }
        if (candidates.empty() && array->elements.empty()) {
            ResolvedType type = makeOwnedType(collectionName);
            type.params.push_back(makeUnknownType("T"));
            if (collectionName == "Array") {
                type.params.push_back(makePlainType("0"));
            }
            candidates.push_back(type);
        }
        return capOptions(std::move(candidates));
    }
    if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
        std::vector<ResolvedType> combos;
        ResolvedType base;
        base.name = "Tuple";
        base.category = TypeCategory::Plain;
        combos.push_back(base);
        for (auto& element : tuple->elements) {
            const std::vector<ResolvedType> options =
                optionsFor(element.get());
            if (options.empty()) {
                return {};
            }
            std::vector<ResolvedType> next;
            for (const ResolvedType& combo : combos) {
                for (const ResolvedType& option : options) {
                    ResolvedType type = combo;
                    type.params.push_back(peelRefType(
                        numeric_literals::
                            normalizeInferredLiteralType(option)));
                    next.push_back(type);
                }
            }
            combos = capOptions(std::move(next));
            if (combos.empty()) {
                return {};
            }
        }
        return combos;
    }
    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        std::vector<ResolvedType> candidates;
        for (const ResolvedType& object :
             optionsFor(member->object.get())) {
            const ResolvedType base = peelRefType(object);
            if (base.name == "Tuple") {
                const auto index =
                    parseTupleProjectionIndex(member->member);
                if (index.has_value() &&
                    *index < base.params.size()) {
                    candidates.push_back(
                        adaptMemberType(object, base.params[*index]));
                }
                continue;
            }
            if (const ShapeInfo* info = lookupShapeForType(base);
                info && info->fields.contains(member->member)) {
                std::unordered_map<std::string, ResolvedType>
                    bindings;
                for (size_t i = 0; i < info->typeParams.size() &&
                                    i < base.params.size();
                     ++i) {
                    bindings[info->typeParams[i]] = base.params[i];
                }
                ResolvedType fieldType = substituteType(
                    info->fields.at(member->member), bindings);
                candidates.push_back(
                    adaptMemberType(object, fieldType));
            }
        }
        return capOptions(std::move(candidates));
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        std::vector<ResolvedType> candidates;
        for (const ResolvedType& object :
             optionsFor(index->object.get())) {
            if ((object.name == "Vec" || object.name == "Array" ||
                 object.name == "Span") &&
                !object.params.empty()) {
                candidates.push_back(object.params.front());
            }
        }
        return capOptions(std::move(candidates));
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        std::vector<ResolvedType> candidates;
        for (const ResolvedType& target :
             optionsFor(borrow->target.get())) {
            candidates.push_back(asViewType(
                peelRefType(target),
                borrow->isMutable ? "ref mut" : "ref"));
        }
        return capOptions(std::move(candidates));
    }
    if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        if (binary->op == "is" || binary->op == "==" ||
            binary->op == "!=" || binary->op == "<" ||
            binary->op == "<=" || binary->op == ">" ||
            binary->op == ">=" || binary->op == "and" ||
            binary->op == "or" || binary->op == "in") {
            return {makePlainType("Bool")};
        }
        if (const auto peek = peekBareCaseExprType(expr)) {
            return {*peek};
        }
        return {};
    }
    if (auto* unary = dynamic_cast<UnaryExpr*>(expr)) {
        if (unary->op == "not") {
            return {makePlainType("Bool")};
        }
        return optionsFor(unary->operand.get());
    }
    if (dynamic_cast<FStringExpr*>(expr)) {
        return {makeOwnedType("String")};
    }
    if (const auto peek = peekBareCaseExprType(expr)) {
        return {*peek};
    }
    return {};
}

void SemanticAnalyzer::reportBareCaseAmbiguous(
    Expr* expr, const std::vector<ResolvedType>& candidates,
    const std::string& contextPhrase) {
    const std::string spelled = bareConstructSpelling(expr);
    std::string message;
    if (!spelled.empty()) {
        message = "`" + spelled + "` could be a case of " +
                  candidateListPhrase(candidates) + ", and " +
                  contextPhrase +
                  ", so its type is not determined. Hint: annotate "
                  "the value first, for example `val value: " +
                  candidates.front().describeDiagnostic() + " = " + spelled +
                  "`, then use `value` here.";
    } else {
        message = "This expression could have type " +
                  candidateListPhrase(candidates) + ", and " +
                  contextPhrase +
                  ", so its type is not determined. Hint: annotate "
                  "the value with the type you mean first, then use "
                  "that binding here.";
    }
    reportError(expr, message, "CAT0116");
}

namespace {

bool bareArgOptionViable(const ResolvedType& option,
                         const ResolvedType& pattern) {
    if (pattern.isUnknown() || option.isUnknown()) {
        return true;
    }
    if (numeric_literals::isNumericLiteralType(option)) {
        return numeric_literals::isConcreteNumericType(pattern) ||
               numeric_literals::isNumericLiteralType(pattern);
    }
    const ResolvedType actual = peelRefType(
        numeric_literals::normalizeInferredLiteralType(option));
    const ResolvedType expected = peelRefType(pattern);
    if (actual.name == "Fn" && expected.name == "Fn") {
        if (actual.params.size() != expected.params.size()) {
            return false;
        }
        for (size_t i = 0; i < actual.params.size(); ++i) {
            if (!mergeCandidateTypes(actual.params[i],
                                     expected.params[i])
                     .has_value()) {
                return false;
            }
        }
        return true;
    }
    return canAssignType(actual, expected) ||
           sameType(actual, expected);
}

std::string undeterminedExampleType(
    const SemanticAnalyzer& sema, const ResolvedType& candidate) {
    if (const ChoiceInfo* info = sema.lookupChoiceForType(candidate)) {
        return spelledChoiceType(candidate.name, info);
    }
    return candidate.describeDiagnostic();
}

} // namespace

ResolvedType SemanticAnalyzer::analyzeMethodReceiver(
    CallExpr* call, MemberExpr* member,
    const ResolvedType* expectedType, bool& handledError) {
    handledError = false;
    Expr* receiver = member->object.get();
    const std::string& methodName = member->member;
    const auto plain = [this, receiver]() {
        return analyzeExpr(receiver);
    };
    if (bareCaseNamesInExpectedPosition(receiver).empty() ||
        bareCaseExprShadowed(receiver)) {
        return plain();
    }
    const std::vector<ResolvedType> candidates =
        bareCaseConstructCandidates(receiver);
    if (candidates.empty()) {
        const ResolvedType type = plain();
        if (type.isUnknown()) {
            // The receiver's own root error is reported; a
            // bare-case argument must not cascade a second
            // one against a method that was never resolved.
            for (auto& arg : call->args) {
                if (!bareCaseNamesInExpectedPosition(arg.get())
                         .empty()) {
                    const std::vector<ResolvedType> argCandidates =
                        bareCaseConstructCandidates(arg.get());
                    if (!argCandidates.empty()) {
                        analyzeExpr(arg.get(),
                                    &argCandidates.front());
                        continue;
                    }
                }
                analyzeExpr(arg.get());
            }
            handledError = true;
        }
        return type;
    }

    struct ReceiverCandidate {
        ResolvedType type;
        std::optional<MethodSignature> method;
        bool viable = false;
        bool constrained = false;
    };
    const auto analyzeSuppressedArgs =
        [this, call](const std::optional<MethodSignature>& method) {
            for (size_t i = 0; i < call->args.size(); ++i) {
                Expr* arg = call->args[i].get();
                const ResolvedType* param =
                    method.has_value() &&
                            i < method->function.paramTypes.size()
                        ? &method->function.paramTypes[i]
                        : nullptr;
                if (!bareCaseNamesInExpectedPosition(arg).empty() &&
                    !bareCaseExprShadowed(arg)) {
                    if (param &&
                        bareCaseCandidateDetermines(
                            arg,
                            bareCaseNamesInExpectedPosition(arg),
                            peelRefType(*param))) {
                        analyzeExpr(arg, param);
                        continue;
                    }
                    const std::vector<ResolvedType> argCandidates =
                        bareCaseConstructCandidates(arg);
                    if (!argCandidates.empty()) {
                        analyzeExpr(arg, &argCandidates.front());
                        continue;
                    }
                }
                analyzeExpr(arg, param);
            }
        };
    const auto reportUndetermined =
        [this, receiver, &methodName](const ResolvedType& candidate) {
            const std::vector<std::string> leaves =
                unknownLeafNames(candidate);
            const std::string spelled =
                bareConstructSpelling(receiver);
            const std::string example =
                undeterminedExampleType(*this, candidate);
            std::string message =
                (spelled.empty()
                     ? "This receiver could be `" +
                           candidate.describeDiagnostic() + "`"
                     : "`" + spelled + "` is a case of choice `" +
                           candidate.name + "`") +
                ", and method `" + methodName + "(...)` determines `" +
                candidate.name +
                "`, but nothing determines its type argument" +
                (leaves.size() == 1 ? " " : "s ") +
                joinNames(leaves) +
                ". Hint: annotate the value first, for example "
                "`val value: " +
                example + " = " +
                (spelled.empty() ? std::string("...") : spelled) +
                "`, then call `value." + methodName + "(...)`; or "
                "construct a case whose payload determines " +
                joinNames(leaves) + ".";
            reportError(receiver, message, "CAT0116");
        };

    std::vector<ReceiverCandidate> evaluated;
    for (const ResolvedType& rawCandidate : candidates) {
        ReceiverCandidate entry;
        entry.type = rawCandidate;
        entry.method = lookupMethodSignature(
            peelRefType(entry.type), methodName, call->args.size());
        if (!entry.method.has_value()) {
            evaluated.push_back(std::move(entry));
            continue;
        }
        // Bind generic leaves of the receiver from the
        // arguments and the expected result: `off.at(7)`
        // binds `Flag[Int32]` from the argument, and
        // `val f: Flag[Color] = off.flip()` from the result.
        bool argsViable = true;
        for (size_t i = 0; i < call->args.size() &&
                            i < entry.method->function.paramTypes.size();
             ++i) {
            Expr* arg = call->args[i].get();
            std::vector<ResolvedType> options;
            if (!bareCaseNamesInExpectedPosition(arg).empty() &&
                !bareCaseExprShadowed(arg)) {
                options = bareCaseConstructCandidates(arg);
            }
            if (options.empty()) {
                if (const auto peek = peekBareCaseExprType(arg)) {
                    options.push_back(*peek);
                }
            }
            if (options.empty()) {
                continue;
            }
            bool optionViable = false;
            for (const ResolvedType& option : options) {
                ResolvedType filled =
                    entry.method->function.paramTypes[i];
                ResolvedType adapted = option;
                adapted.viewKind = filled.viewKind;
                mergeInferredType(filled, adapted);
                if (!bareArgOptionViable(option, filled)) {
                    continue;
                }
                std::unordered_map<std::string, ResolvedType>
                    bindings;
                extractUnknownBindings(
                    entry.method->function.paramTypes[i], filled,
                    bindings);
                entry.type =
                    applyUnknownBindings(entry.type, bindings);
                optionViable = true;
                break;
            }
            if (!optionViable) {
                argsViable = false;
            }
        }
        bool expectedViable = true;
        if (expectedType && !expectedType->isUnknown() &&
            !expectedType->isOpaqueExternal()) {
            ResolvedType filled = entry.method->function.returnType;
            ResolvedType adapted = *expectedType;
            adapted.viewKind = filled.viewKind;
            mergeInferredType(filled, adapted);
            std::unordered_map<std::string, ResolvedType> bindings;
            extractUnknownBindings(
                entry.method->function.returnType, filled, bindings);
            entry.type = applyUnknownBindings(entry.type, bindings);
            expectedViable =
                bareArgOptionViable(filled, *expectedType) ||
                canAssignType(peelRefType(filled),
                              peelRefType(*expectedType));
        }
        // Re-resolve the method on the bound receiver so bound
        // checks and the return type carry the bound leaves.
        if (const auto rebound = lookupMethodSignature(
                peelRefType(entry.type), methodName,
                call->args.size())) {
            entry.method = rebound;
        }
        const bool arityViable =
            entry.method->function.paramTypes.size() ==
                call->args.size() ||
            (entry.method->isBuiltin && methodName == "span" &&
             call->args.empty());
        bool boundsViable = true;
        for (const BoundCheck& check : entry.method->boundChecks) {
            if (typeHasUnknownLeaf(check.actual) ||
                !satisfiesContract(check.actual, check.contract,
                                   check.contractArgs,
                                   currentBounds)) {
                boundsViable = false;
            }
        }
        const bool mutabilityViable =
            entry.method->receiverType.viewKind != "ref mut" ||
            entry.type.viewKind == "ref mut";
        // A container literal's element is determined only
        // when the method constrains that element: through a
        // `Show`/`Hash`/`Equal` bound, an argument whose
        // parameter mentions the element type, a bound check
        // on it, or an expected result mentioning it. A
        // `len()` every element type satisfies determines
        // nothing, however unique the element case's owner.
        const bool containerCandidate =
            entry.type.name == "Vec" || entry.type.name == "Array" ||
            entry.type.name == "Set" || entry.type.name == "Map" ||
            entry.type.name == "Queue" ||
            entry.type.name == "Anchor" ||
            entry.type.name == "Span";
        entry.constrained = !containerCandidate;
        if (containerCandidate) {
            if (methodName == "show" || methodName == "hash" ||
                methodName == "equal") {
                entry.constrained = true;
            }
            std::vector<ResolvedType> leaves;
            for (size_t i = 0; i < entry.type.params.size(); ++i) {
                if (entry.type.name == "Array" && i == 1) {
                    continue;
                }
                leaves.push_back(entry.type.params[i]);
            }
            for (size_t i = 0;
                 i < entry.method->function.paramTypes.size() &&
                 i < call->args.size();
                 ++i) {
                for (const ResolvedType& leaf : leaves) {
                    if (typeContainsSubterm(
                            entry.method->function.paramTypes[i],
                            leaf)) {
                        entry.constrained = true;
                    }
                }
            }
            if (expectedType && !expectedType->isUnknown()) {
                for (const ResolvedType& leaf : leaves) {
                    if (typeContainsSubterm(
                            entry.method->function.returnType,
                            leaf)) {
                        entry.constrained = true;
                    }
                }
            }
            for (const BoundCheck& check :
                 entry.method->boundChecks) {
                for (const ResolvedType& leaf : leaves) {
                    if (typeContainsSubterm(check.actual, leaf)) {
                        entry.constrained = true;
                    }
                }
            }
        }
        entry.viable = arityViable && argsViable && expectedViable &&
                       boundsViable && mutabilityViable &&
                       entry.constrained &&
                       !typeHasUnknownLeaf(entry.type);
        evaluated.push_back(std::move(entry));
    }
    // Distinct candidate types, first evaluation wins.
    std::vector<ReceiverCandidate> distinct;
    for (ReceiverCandidate& entry : evaluated) {
        const bool seen = std::any_of(
            distinct.begin(), distinct.end(),
            [&](const ReceiverCandidate& other) {
                return sameType(other.type, entry.type) &&
                       other.type.nominalIdentity ==
                           entry.type.nominalIdentity &&
                       other.type.viewKind == entry.type.viewKind;
            });
        if (!seen) {
            distinct.push_back(std::move(entry));
        }
    }
    evaluated = std::move(distinct);

    std::vector<ReceiverCandidate*> viable;
    std::vector<ReceiverCandidate*> methodCandidates;
    for (ReceiverCandidate& entry : evaluated) {
        if (entry.viable) {
            viable.push_back(&entry);
        }
        if (entry.method.has_value() && entry.constrained) {
            methodCandidates.push_back(&entry);
        }
    }
    if (viable.size() == 1) {
        return analyzeExpr(receiver, &viable.front()->type);
    }
    if (viable.size() > 1) {
        std::vector<ResolvedType> types;
        for (const ReceiverCandidate* entry : viable) {
            types.push_back(entry->type);
        }
        reportBareCaseAmbiguous(
            receiver, types,
            "method `" + methodName +
                "(...)` is available on every candidate");
        analyzeExpr(receiver, &viable.front()->type);
        analyzeSuppressedArgs(viable.front()->method);
        handledError = true;
        return makeUnknownType();
    }
    if (methodCandidates.size() == 1) {
        ReceiverCandidate& entry = *methodCandidates.front();
        if (typeHasUnknownLeaf(entry.type)) {
            reportUndetermined(entry.type);
            analyzeExpr(receiver, &entry.type);
            analyzeSuppressedArgs(entry.method);
            handledError = true;
            return makeUnknownType();
        }
        // The method selected the one receiver type; its
        // arity, argument, bound, or mutability disagreement
        // is the ordinary precise diagnostic of the call
        // path, not a missing annotation.
        return analyzeExpr(receiver, &entry.type);
    }
    if (methodCandidates.size() > 1) {
        std::vector<ResolvedType> types;
        for (const ReceiverCandidate* entry : methodCandidates) {
            types.push_back(entry->type);
        }
        reportBareCaseAmbiguous(
            receiver, types,
            "method `" + methodName +
                "(...)` does not select one candidate");
        analyzeExpr(receiver, &methodCandidates.front()->type);
        analyzeSuppressedArgs(methodCandidates.front()->method);
        handledError = true;
        return makeUnknownType();
    }
    if (evaluated.size() == 1 &&
        evaluated.front().type.name != "Vec" &&
        evaluated.front().type.name != "Array" &&
        evaluated.front().type.name != "Set" &&
        evaluated.front().type.name != "Map" &&
        evaluated.front().type.name != "Queue" &&
        evaluated.front().type.name != "Anchor" &&
        evaluated.front().type.name != "Span") {
        // One receiver type and no such method on it: the
        // ordinary unknown-method (or missing-`Show`)
        // diagnostic names that type exactly.
        return analyzeExpr(receiver, &evaluated.front().type);
    }
    if (evaluated.size() > 1) {
        std::vector<ResolvedType> types;
        for (const ReceiverCandidate& entry : evaluated) {
            types.push_back(entry.type);
        }
        reportBareCaseAmbiguous(
            receiver, types,
            "no candidate provides method `" + methodName +
                "(...)`");
        analyzeExpr(receiver, &evaluated.front().type);
        analyzeSuppressedArgs(std::nullopt);
        handledError = true;
        return makeUnknownType();
    }
    // A container literal whose element the method does not
    // constrain: the bare element keeps its CAT0116 root.
    const ResolvedType type = plain();
    if (type.isUnknown()) {
        analyzeSuppressedArgs(std::nullopt);
        handledError = true;
    }
    return type;
}

ResolvedType SemanticAnalyzer::analyzeIsExpr(BinaryExpr* binary) {
    Expr* left = binary->left.get();
    const auto* variantIdent =
        dynamic_cast<const IdentExpr*>(binary->right.get());
    const std::string variantName =
        variantIdent ? variantIdent->name : std::string{};
    const ResolvedType boolType = makePlainType("Bool");
    const auto finishPlain = [this, binary, left, &variantName,
                              &boolType]() {
        const ResolvedType leftType = analyzeExpr(left);
        if (!leftType.isUnknown()) {
            const ChoiceInfo* choice =
                lookupChoiceForType(leftType);
            if (choice == nullptr) {
                reportError(
                    binary,
                    "Operator `is` only tests a choice variant, but the "
                    "left side has type " +
                        leftType.describeDiagnostic() +
                        ". Hint: write `value is variant` where `value` is "
                        "a choice (or Result/Maybe), for example "
                        "`shape is circle`; use `==` to compare plain values.",
                    "CAT0101");
            } else if (!choice->variants.contains(variantName)) {
                std::string known;
                for (const std::string& tag : choice->variantOrder) {
                    if (!known.empty()) {
                        known += ", ";
                    }
                    known += "`" + tag + "`";
                }
                reportError(
                    binary->right.get(),
                    "Unknown choice variant '" + variantName +
                        "' for type '" + leftType.name +
                        "'. Hint: `" + leftType.name +
                        "` declares " + known + ".",
                    "CAT0103");
            }
        }
        analysisResult.exprTypes[binary] = boolType;
        return boolType;
    };
    if (bareCaseNamesInExpectedPosition(left).empty() ||
        bareCaseExprShadowed(left)) {
        return finishPlain();
    }
    const std::vector<ResolvedType> candidates =
        bareCaseConstructCandidates(left);
    if (candidates.empty()) {
        return finishPlain();
    }
    std::vector<ResolvedType> tagCandidates;
    for (const ResolvedType& candidate : candidates) {
        if (const ChoiceInfo* info =
                lookupChoiceForType(candidate);
            info && info->variants.contains(variantName)) {
            tagCandidates.push_back(candidate);
        }
    }
    std::vector<ResolvedType> viable;
    for (const ResolvedType& candidate : tagCandidates) {
        if (!typeHasUnknownLeaf(candidate)) {
            viable.push_back(candidate);
        }
    }
    if (viable.size() == 1) {
        analyzeExpr(left, &viable.front());
        analysisResult.exprTypes[binary] = boolType;
        return boolType;
    }
    if (viable.size() > 1) {
        reportBareCaseAmbiguous(
            left, viable,
            "variant tag `" + variantName +
                "` belongs to every candidate");
        analyzeExpr(left, &viable.front());
        analysisResult.exprTypes[binary] = boolType;
        return boolType;
    }
    if (tagCandidates.size() == 1) {
        const ResolvedType& candidate = tagCandidates.front();
        const std::vector<std::string> leaves =
            unknownLeafNames(candidate);
        const std::string spelled = bareConstructSpelling(left);
        reportError(
            left,
            (spelled.empty()
                 ? "This value could be `" + candidate.describeDiagnostic() +
                       "`"
                 : "`" + spelled + "` is a case of choice `" +
                       candidate.name + "`") +
                ", and the `is " + variantName + "` tag determines `" +
                candidate.name +
                "`, but nothing determines its type argument" +
                (leaves.size() == 1 ? " " : "s ") +
                joinNames(leaves) +
                ". Hint: annotate the value first, for example "
                "`val value: " +
                undeterminedExampleType(*this, candidate) + " = " +
                (spelled.empty() ? std::string("...") : spelled) +
                "`, then write `value is " + variantName +
                "`; or construct a case whose payload determines " +
                joinNames(leaves) + ".",
            "CAT0116");
        analyzeExpr(left, &candidate);
        analysisResult.exprTypes[binary] = boolType;
        return boolType;
    }
    if (tagCandidates.size() > 1) {
        reportBareCaseAmbiguous(
            left, tagCandidates,
            "variant tag `" + variantName +
                "` belongs to every candidate");
        analyzeExpr(left, &tagCandidates.front());
        analysisResult.exprTypes[binary] = boolType;
        return boolType;
    }
    // No candidate declares the tag.
    analyzeExpr(left, &candidates.front());
    const auto tagOwners = bareCaseOwners(variantName);
    if (!tagOwners.empty()) {
        std::vector<ResolvedType> ownerTypes;
        for (const auto& [name, info] : tagOwners) {
            ownerTypes.push_back(bareCaseChoiceType(name, info));
        }
        const std::string spelled = bareConstructSpelling(left);
        std::string message;
        if (!spelled.empty() && candidates.size() == 1) {
            message = "`" + spelled + "` is a case of `" +
                      candidates.front().describeDiagnostic() + "`, but `is " +
                      variantName + "` tests a case of " +
                      candidateListPhrase(ownerTypes) + ".";
        } else {
            message = "The left side could be " +
                      candidateListPhrase(candidates) + ", but `is " +
                      variantName + "` tests a case of " +
                      candidateListPhrase(ownerTypes) + ".";
        }
        if (const ChoiceInfo* info =
                lookupChoiceForType(candidates.front())) {
            message += " Hint: test one of its cases (" +
                       joinNames(info->variantOrder) +
                       ") here, or change the left side to a " +
                       candidateListPhrase(ownerTypes) + " value.";
        }
        reportError(binary, message, "CAT0101");
        analysisResult.exprTypes[binary] = boolType;
        return boolType;
    }
    // A case-only miss against a candidate's variant is the
    // spelling tutor, not an unknown variant.
    for (const ResolvedType& candidate : candidates) {
        const ChoiceInfo* info = lookupChoiceForType(candidate);
        if (!info) {
            continue;
        }
        for (const std::string& variant : info->variantOrder) {
            if (variant != variantName &&
                foldedCaseName(variant) ==
                    foldedCaseName(variantName)) {
                reportError(
                    binary->right.get(),
                    "`" + variantName +
                        "` is not a case spelling here; did you mean `" +
                        variant + "`, a case of choice `" +
                        candidate.name +
                        "`? Cases are case-sensitive. Hint: write "
                        "`value is " +
                        variant + "`.",
                    "CAT0116");
                analysisResult.exprTypes[binary] = boolType;
                return boolType;
            }
        }
    }
    if (candidates.size() == 1) {
        const ChoiceInfo* info =
            lookupChoiceForType(candidates.front());
        std::string known;
        if (info) {
            for (const std::string& tag : info->variantOrder) {
                if (!known.empty()) {
                    known += ", ";
                }
                known += "`" + tag + "`";
            }
        }
        reportError(
            binary->right.get(),
            "Unknown choice variant '" + variantName + "' for type '" +
                candidates.front().name + "'. Hint: `" +
                candidates.front().name + "` declares " + known + ".",
            "CAT0103");
    } else {
        reportBareCaseAmbiguous(
            left, candidates,
            "variant tag `" + variantName +
                "` belongs to none of the candidates");
    }
    analysisResult.exprTypes[binary] = boolType;
    return boolType;
}

bool SemanticAnalyzer::analyzeBareCaseShowContext(
    Expr* expr, ResolvedType& type, bool printContext) {
    if (bareCaseNamesInExpectedPosition(expr).empty() ||
        bareCaseExprShadowed(expr)) {
        return false;
    }
    const std::vector<ResolvedType> candidates =
        bareCaseConstructCandidates(expr);
    if (candidates.empty()) {
        return false;
    }
    std::vector<ResolvedType> viable;
    for (const ResolvedType& candidate : candidates) {
        // `Show` selects the candidate even when `println`
        // itself cannot print that type directly (a choice
        // value): the caller's ordinary print diagnostic then
        // names the selected type, and two `Show` candidates
        // stay ambiguous here.
        if (!typeHasUnknownLeaf(candidate) &&
            satisfiesContract(candidate, "Show", {},
                              currentBounds)) {
            viable.push_back(candidate);
        }
    }
    const std::string contextName =
        printContext ? "`println`" : "f-string interpolation";
    if (viable.size() == 1) {
        type = analyzeExpr(expr, &viable.front());
        return true;
    }
    if (viable.size() > 1) {
        reportBareCaseAmbiguous(
            expr, viable,
            "every candidate implements `Show` for " + contextName);
        analyzeExpr(expr, &viable.front());
        type = makeUnknownType();
        return true;
    }
    if (candidates.size() == 1) {
        const ResolvedType& candidate = candidates.front();
        if (typeHasUnknownLeaf(candidate) &&
            lookupChoiceForType(candidate) != nullptr) {
            const std::vector<std::string> leaves =
                unknownLeafNames(candidate);
            const std::string spelled =
                bareConstructSpelling(expr);
            reportError(
                expr,
                (spelled.empty()
                     ? "This value could be `" +
                           candidate.describeDiagnostic() + "`"
                     : "`" + spelled + "` is a case of choice `" +
                           candidate.name + "`") +
                    ", and " + contextName +
                    " requires a `Show` value, but nothing "
                    "determines its type argument" +
                    (leaves.size() == 1 ? " " : "s ") +
                    joinNames(leaves) +
                    ". Hint: annotate the value first, for example "
                    "`val value: " +
                    undeterminedExampleType(*this, candidate) +
                    " = " +
                    (spelled.empty() ? std::string("...") : spelled) +
                    "`, then use `value` here; or construct a case "
                    "whose payload determines " +
                    joinNames(leaves) + ".",
                "CAT0116");
            analyzeExpr(expr, &candidate);
            type = makeUnknownType();
            return true;
        }
        // One candidate without `Show`: the caller's ordinary
        // print/f-string diagnostic names that type exactly.
        type = analyzeExpr(expr, &candidate);
        return true;
    }
    reportBareCaseAmbiguous(
        expr, candidates,
        "no candidate is selected by `Show` for " + contextName);
    analyzeExpr(expr, &candidates.front());
    type = makeUnknownType();
    return true;
}

ResolvedType SemanticAnalyzer::analyzeConditionExpr(Expr* expr) {
    if (!bareCaseNamesInExpectedPosition(expr).empty() &&
        !bareCaseExprShadowed(expr)) {
        const std::vector<ResolvedType> candidates =
            bareCaseConstructCandidates(expr);
        if (candidates.size() == 1) {
            if (typeHasUnknownLeaf(candidates.front())) {
                reportBareCaseAmbiguous(
                    expr, candidates,
                    "a condition must be `Bool` and nothing "
                    "determines the candidate's type argument");
                analyzeExpr(expr, &candidates.front());
                return makeUnknownType();
            }
            return analyzeExpr(expr, &candidates.front());
        }
        if (candidates.size() > 1) {
            reportBareCaseAmbiguous(
                expr, candidates,
                "a condition must be `Bool`, which selects none "
                "of the candidates");
            analyzeExpr(expr, &candidates.front());
            return makeUnknownType();
        }
    }
    if (dynamic_cast<CallExpr*>(expr)) {
        const ResolvedType boolType = makePlainType("Bool");
        return analyzeExpr(expr, &boolType);
    }
    return analyzeExpr(expr);
}

std::optional<ResolvedType> SemanticAnalyzer::bareCaseSoleCandidate(
    Expr* expr, bool& ambiguous) const {
    ambiguous = false;
    if (bareCaseNamesInExpectedPosition(expr).empty() ||
        bareCaseExprShadowed(expr)) {
        return std::nullopt;
    }
    const std::vector<ResolvedType> candidates =
        bareCaseConstructCandidates(expr);
    if (candidates.size() == 1) {
        return candidates.front();
    }
    ambiguous = candidates.size() > 1;
    return std::nullopt;
}

bool SemanticAnalyzer::analyzeBareCaseOperand(
    Expr* expr, ResolvedType& type,
    const std::string& contextPhrase) {
    if (bareCaseNamesInExpectedPosition(expr).empty() ||
        bareCaseExprShadowed(expr)) {
        return false;
    }
    const std::vector<ResolvedType> candidates =
        bareCaseConstructCandidates(expr);
    if (candidates.empty()) {
        return false;
    }
    if (candidates.size() == 1) {
        if (typeHasUnknownLeaf(candidates.front())) {
            reportBareCaseAmbiguous(
                expr, candidates,
                contextPhrase +
                    ", and nothing determines the candidate's "
                    "type argument");
            analyzeExpr(expr, &candidates.front());
            type = makeUnknownType();
            return true;
        }
        type = analyzeExpr(expr, &candidates.front());
        return true;
    }
    reportBareCaseAmbiguous(expr, candidates, contextPhrase);
    analyzeExpr(expr, &candidates.front());
    type = makeUnknownType();
    return true;
}

bool SemanticAnalyzer::analyzeBareConstructWithoutContext(
    Expr* expr, ResolvedType& type) {
    if (bareCaseNamesInExpectedPosition(expr).empty() ||
        bareCaseExprShadowed(expr) ||
        dynamic_cast<IdentExpr*>(expr)) {
        return false;
    }
    const std::vector<ResolvedType> candidates =
        bareCaseConstructCandidates(expr);
    if (candidates.empty()) {
        return false;
    }
    if (candidates.size() > 1) {
        reportBareCaseAmbiguous(
            expr, candidates,
            "no expected type here selects one candidate");
        analyzeExpr(expr, &candidates.front());
        type = makeUnknownType();
        return true;
    }
    const ResolvedType& candidate = candidates.front();
    const std::string spelled = bareConstructSpelling(expr);
    if (typeHasUnknownLeaf(candidate)) {
        const std::vector<std::string> leaves =
            unknownLeafNames(candidate);
        reportError(
            expr,
            (spelled.empty()
                 ? "This expression could be `" +
                       candidate.describeDiagnostic() + "`"
                 : "`" + spelled + "` is a case of choice `" +
                       candidate.name + "`") +
                ", but no expected type here determines its type "
                "argument" +
                (leaves.size() == 1 ? " " : "s ") +
                joinNames(leaves) +
                ". Hint: annotate the binding, for example `val "
                "value: " +
                undeterminedExampleType(*this, candidate) + " = " +
                (spelled.empty() ? std::string("...") : spelled) +
                "`, or pass it where that type is expected.",
            "CAT0116");
        analyzeExpr(expr, &candidate);
        type = makeUnknownType();
        return true;
    }
    reportError(
        expr,
        (spelled.empty()
             ? "This expression could be constructed as `" +
                   candidate.describeDiagnostic() + "`"
             : "`" + spelled +
                   "` is constructed where the expected type is "
                   "known") +
            ", but no expected type determines it here; the case "
            "name alone does not say the type is `" +
            candidate.describeDiagnostic() +
            "`. Hint: annotate the binding, for example `val "
            "value: " +
            candidate.describeDiagnostic() + " = " +
            (spelled.empty() ? std::string("...") : spelled) +
            "`, or pass it where a `" + candidate.describeDiagnostic() +
            "` is expected.",
        "CAT0116");
    type = analyzeExpr(expr, &candidate);
    return true;
}


bool SemanticAnalyzer::rejectBareMemberValue(MemberExpr* member,
                                             ResolvedType& type) {
    const auto* objectIdent =
        dynamic_cast<const IdentExpr*>(member->object.get());
    if (!objectIdent) {
        return false;
    }
    const std::string& name = objectIdent->name;
    const auto sym = lookupSymbol(name);
    const bool builtinHead =
        !sym && (typeCatalog.isBuiltinTypeName(name) ||
                 isBuiltinContractName(name));
    if (!builtinHead &&
        (!sym || (sym->kind != SymbolKind::Shape &&
                  sym->kind != SymbolKind::Choice &&
                  sym->kind != SymbolKind::Contract))) {
        return false;
    }

    std::string spelled = name;
    if (!member->typeArgs.empty()) {
        spelled += "[";
        for (size_t i = 0; i < member->typeArgs.size(); ++i) {
            if (i != 0) {
                spelled += ", ";
            }
            spelled += spellTypeNode(*member->typeArgs[i]);
        }
        spelled += "]";
    }
    const std::string path = spelled + "." + member->member;
    const std::string& memberName = member->member;

    if (sym && sym->kind == SymbolKind::Choice) {
        const ChoiceInfo* info = lookupChoice(name);
        if (info && info->variants.contains(memberName)) {
            const std::string caseSpelled =
                info->variants.at(memberName).payloadTypes.empty()
                    ? memberName
                    : memberName + "(...)";
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + path +
                    "` is not how a case is constructed: cases "
                    "are written by their bare name where the "
                    "expected type is known, for example `val "
                    "value: " +
                    (member->typeArgs.empty()
                         ? spelledChoiceType(name, info)
                         : spelled) +
                    " = " + caseSpelled + "`.", "CAT0116");
            type = makeUnknownType(name);
            analysisResult.exprTypes[member] = type;
            return true;
        }
    }

    if (sym && sym->kind == SymbolKind::Contract) {
        const auto it = analysisResult.contractsByName.find(name);
        const FunctionSignature* method = nullptr;
        if (it != analysisResult.contractsByName.end()) {
            const auto methodIt = it->second.methods.find(memberName);
            if (methodIt != it->second.methods.end()) {
                method = &methodIt->second;
            }
        }
        if (method && method->receiverType.has_value()) {
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + memberName + "` is a contract method of `" +
                    name +
                    "` and needs a receiver value, so it cannot "
                    "be read through the contract name. Hint: call "
                    "it on a value whose type implements `" +
                    name + "`, for example `value." + memberName +
                    "(...)`.", "CAT0116");
        } else if (method) {
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + memberName +
                    "` is an associated function of contract `" +
                    name + "`, but `" + path +
                    "` names no implementing type to call it on. "
                    "Hint: call it through the implementing type, "
                    "for example `Point." +
                    memberName + "(...)`.", "CAT0116");
        } else {
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + name + "` does not declare a member `" +
                    memberName +
                    "`. Hint: call contract methods on a value "
                    "whose type implements `" +
                    name + "`, for example `value.method(...)`.", "CAT0103");
        }
        type = makeUnknownType(name);
        analysisResult.exprTypes[member] = type;
        return true;
    }

    if (builtinHead) {
        const bool knownAssociated =
            memberName == "default" ||
            (name == "String" && memberName == "from") ||
            (name == "Char" && memberName == "from") ||
            (name == "Anchor" && memberName == "new") ||
            (name == "Arena" && memberName == "new") ||
            (name == "Pool" && memberName == "new");
        if (name == "String" && memberName == "from") {
            // Staged by name (ratified design decision, 2026-12-23): not a value and
            // not a usable call today; Str goes through
            // to_string(), a non-Str source is not ratified yet.
            reportError(
                spanOr(member->memberSpan, member->span),
                "`String.from` is staged for a future non-`Str` "
                "source and accepts no source yet. Hint: for a "
                "`Str` source write `value.to_string()`; that is "
                "the one way from `Str` to owned `String`.", "CAT0113");
        } else if (knownAssociated) {
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + path +
                    "` is a function, not a value. Hint: call it, "
                    "for example `" +
                    path +
                    (memberName == "default" ? "()`." : "(...)`."), "CAT0116");
        } else if (isBuiltinContractName(name)) {
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + name + "` is a builtin contract, not a "
                "value, and it declares no member `" +
                    memberName +
                    "`. Hint: use it as a bound, for example "
                    "`with T: " +
                    name + "`.", "CAT0116");
        } else {
            reportError(
                spanOr(member->memberSpan, member->span),
                "`" + name + "` does not declare a member `" +
                    memberName + "`. " + builtinTypeHint(name), "CAT0103");
        }
        type = makeUnknownType(name);
        analysisResult.exprTypes[member] = type;
        return true;
    }

    // Shape or choice head: an associated function, a receiver
    // method, a field, or an unknown member.
    const FunctionSignature* signature =
        lookupFunctionSignature(name + "." + memberName);
    if (signature && !signature->receiverType.has_value()) {
        reportError(
            spanOr(member->memberSpan, member->span),
            "`" + path +
                "` is a function, not a value. Hint: call it, for "
                "example `" +
                path +
                "(...)`; to pass behavior as a value, wrap it in "
                "a closure.", "CAT0116");
    } else if (signature || memberName == "show") {
        reportError(
            spanOr(member->memberSpan, member->span),
            "`" + memberName + "` is a method of `" + name +
                "` and needs a receiver value, so it cannot be "
                "read through the type name. Hint: call it on a "
                "value, for example `value." +
                memberName + "(...)`.", "CAT0116");
    } else if (memberName == "default") {
        reportError(
            spanOr(member->memberSpan, member->span),
            "`" + path +
                "` is a function, not a value. Hint: call it, for "
                "example `" +
                path + "()`.", "CAT0116");
    } else if (const ShapeInfo* info = lookupShape(name);
               info && info->fields.contains(memberName)) {
        reportError(
            spanOr(member->memberSpan, member->span),
            "`" + path + "` is a field of `" + name +
                "` and needs a receiver value, so it cannot be "
                "read through the type name. Hint: read it on a "
                "value, for example `value." +
                memberName + "`.", "CAT0116");
    } else if (sym->kind == SymbolKind::Choice) {
        const ChoiceInfo* info = lookupChoice(name);
        std::string hint =
            "Hint: construct a case where the expected type is "
            "known, for example `val value: " +
            spelledChoiceType(name, info) + " = " +
            exampleCase(info) + "`";
        if (info && !info->variantOrder.empty()) {
            hint += "; the cases are " +
                    joinNames(info->variantOrder);
        }
        reportError(member, "`" + name +
                                "` does not declare a member `" +
                                memberName + "`. " + hint + ".", "CAT0103");
    } else {
        reportError(
            spanOr(member->memberSpan, member->span),
            "`" + name + "` does not declare a member `" +
                memberName +
                "`. Hint: fields are read on a value "
                "(`value.field`), receiver methods are called on "
                "a value (`value.method(...)`), and associated "
                "functions are called through the type (`" +
                name + ".new(...)`).", "CAT0103");
    }
    type = makeUnknownType(name);
    analysisResult.exprTypes[member] = type;
    return true;
}

bool SemanticAnalyzer::rejectBareIndexValue(IndexExpr* index,
                                            ResolvedType& type) {
    const auto* headIdent =
        dynamic_cast<const IdentExpr*>(index->object.get());
    if (!headIdent) {
        return false;
    }
    const std::string& name = headIdent->name;
    const auto sym = lookupSymbol(name);
    const bool builtinHead =
        !sym && (typeCatalog.isBuiltinTypeName(name) ||
                 isBuiltinContractName(name));
    if (!builtinHead &&
        (!sym || sym->kind == SymbolKind::Variable)) {
        return false;
    }

    std::string spelled = name;
    if (auto decoded = decodeTypeExpr(index)) {
        spelled = spellTypeNode(*decoded);
    }

    if (sym && sym->kind == SymbolKind::Choice) {
        reportError(index, "`" + spelled +
                               "` is a choice type, not a value. " +
                               choiceValueHint(spelled,
                                               lookupChoice(name)), "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Shape) {
        reportError(
            index,
            "`" + spelled +
                "` is a shape type, not a value. Hint: construct "
                "it with a literal where the expected type is "
                "known, for example `val value: " +
                spelled + " = " + name + " { ... }`.", "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Contract) {
        reportError(index, "`" + spelled +
                               "` is a contract, not a value. "
                               "Hint: use it as a bound, for "
                               "example `with T: " +
                               name + "`.", "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Module) {
        reportError(index, "`" + spelled +
                               "` is a module, not a value. Hint: "
                               "call a shared function through it, "
                               "for example `" +
                               name + ".function(...)`.", "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Function) {
        reportError(
            index,
            "`" + name +
                "` is a function, not a value: a named `fn` is "
                "only called, for example `" +
                name +
                "(...)`, and it cannot be indexed. Hint: to pass "
                "behavior as a value, write a closure `|x| " +
                name + "(x)` with a `fn(A) -> R` type.", "CAT0116");
    } else if (isBuiltinContractName(name)) {
        reportError(index, "`" + spelled +
                               "` is a builtin contract, not a "
                               "value. Hint: use it as a bound, "
                               "for example `with T: " +
                               name + "`.", "CAT0116");
    } else {
        reportError(index, "`" + spelled +
                               "` is a builtin type, not a value. " +
                               builtinTypeHint(name), "CAT0116");
    }
    type = makeUnknownType(name);
    analysisResult.exprTypes[index] = type;
    return true;
}

bool SemanticAnalyzer::rejectBareNameCall(CallExpr* call,
                                          ResolvedType& type) {
    const auto* calleeIdent =
        dynamic_cast<const IdentExpr*>(call->callee.get());
    if (!calleeIdent) {
        return false;
    }
    const std::string& name = calleeIdent->name;
    const auto sym = lookupSymbol(name);
    const bool builtinHead =
        !sym && (typeCatalog.isBuiltinTypeName(name) ||
                 isBuiltinContractName(name));
    if (!builtinHead &&
        (!sym || sym->kind == SymbolKind::Variable ||
         sym->kind == SymbolKind::Function)) {
        return false;
    }

    for (auto& arg : call->args) {
        analyzeExpr(arg.get());
    }
    if (sym && sym->kind == SymbolKind::Choice) {
        const ChoiceInfo* info = lookupChoice(name);
        reportError(
            call,
            "`" + name +
                "` is a choice type, not a callable. " +
                choiceValueHint(spelledChoiceType(name, info),
                                info), "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Contract) {
        reportError(
            call,
            "`" + name +
                "` is a contract, not a callable. Hint: use it "
                "as a bound, for example `with T: " +
                name +
                "`, or call its methods on a value whose type "
                "implements it.", "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Shape) {
        reportError(
            call,
            "`" + name +
                "` is a shape type, not a callable. Hint: "
                "construct it with `" +
                name + " { ... }` or an associated function such "
                       "as `" +
                name + ".new(...)`.", "CAT0116");
    } else if (sym && sym->kind == SymbolKind::Module) {
        reportError(
            call,
            "`" + name +
                "` is a module, not a callable. Hint: call a "
                "shared function through it, for example `" +
                name + ".function(...)`.", "CAT0116");
    } else if (isBuiltinContractName(name)) {
        reportError(call, "`" + name +
                              "` is a builtin contract, not a "
                              "callable. Hint: use it as a bound, "
                              "for example `with T: " +
                              name + "`.", "CAT0116");
    } else {
        reportError(call, "`" + name +
                              "` is a builtin type, not a "
                              "callable. " +
                              builtinTypeHint(name), "CAT0116");
    }
    type = makeUnknownType(name);
    analysisResult.exprTypes[call] = type;
    return true;
}

} // namespace claw::frontend
