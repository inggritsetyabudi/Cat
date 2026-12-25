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
    // type propagates into: the expression itself, a payload
    // argument, a nested if/pick branch tail, a collection
    // element, a generic call's argument (bound through its
    // parameter or the expected result), an Anchor
    // payload. Everywhere else (a concrete parameter, a shape
    // field, a comparison operand) the expected type is
    // already known without the sibling, so nothing defers.
    const std::function<void(Expr*)> collect = [&](Expr* node) {
        if (!node) {
            return;
        }
        if (auto* ident = dynamic_cast<IdentExpr*>(node)) {
            if (isDeclaredCase(ident->name)) {
                addName(ident->name);
            }
            return;
        }
        if (auto* call = dynamic_cast<CallExpr*>(node)) {
            if (isAnchorStaticConstructorCall(call->callee.get())) {
                for (auto& arg : call->args) {
                    collect(arg.get());
                }
                return;
            }
            auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get());
            if (!calleeIdent) {
                return;
            }
            if (isDeclaredCase(calleeIdent->name)) {
                addName(calleeIdent->name);
                for (auto& arg : call->args) {
                    collect(arg.get());
                }
                return;
            }
            const FunctionSignature* signature =
                lookupFunctionSignature(calleeIdent->name);
            if (signature && signature->isGeneric()) {
                for (auto& arg : call->args) {
                    collect(arg.get());
                }
            }
            return;
        }
        if (auto* ifExpr = dynamic_cast<IfExpr*>(node)) {
            collect(blockTailExpr(ifExpr->thenBlock.get()));
            collect(blockTailExpr(ifExpr->elseBlock.get()));
            return;
        }
        if (auto* pickExpr = dynamic_cast<PickExpr*>(node)) {
            for (auto& branch : pickExpr->branches) {
                collect(blockTailExpr(branch.body.get()));
            }
            return;
        }
        if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(node)) {
            for (auto& element : arrayExpr->elements) {
                collect(element.get());
            }
            return;
        }
    };
    collect(expr);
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
    if (candidate.viewKind == "ref" || candidate.viewKind == "ref mut") {
        candidate.viewKind.clear();
        candidate.viewScope.clear();
        candidate.scopeName.clear();
    }
    const std::function<bool(const ResolvedType&, const std::string&)>
        typeDeclaresCase =
            [this, &typeDeclaresCase](const ResolvedType& type,
                                      const std::string& name) {
                if (const ChoiceInfo* info = lookupChoiceForType(type);
                    info && info->variants.contains(name)) {
                    return true;
                }
                return std::any_of(
                    type.params.begin(), type.params.end(),
                    [&](const ResolvedType& param) {
                        return typeDeclaresCase(param, name);
                    });
            };
    const auto treeDeclaresAll = [&]() {
        return std::all_of(caseNames.begin(), caseNames.end(),
                           [&](const std::string& name) {
                               return typeDeclaresCase(candidate, name);
                           });
    };
    // The candidate must match the construct's outer shape:
    // a direct case needs the candidate itself to be its
    // choice (a Vec[Color] sibling does not construct a bare
    // `green` branch), a collection literal needs the same
    // collection, an Anchor payload an Anchor. A nested
    // if/pick or generic call takes the candidate as its
    // result/expected type, so every bare case inside must be
    // declared somewhere in the candidate type. A payload
    // case call only needs its callee declared by the
    // candidate choice; payload arguments then take their
    // expected types from the variant itself.
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const ChoiceInfo* info = lookupChoiceForType(candidate);
        return info && info->variants.contains(ident->name);
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (isAnchorStaticConstructorCall(call->callee.get())) {
            return candidate.name == "Anchor" && treeDeclaresAll();
        }
        if (auto* calleeIdent =
                dynamic_cast<IdentExpr*>(call->callee.get());
            calleeIdent &&
            std::find(caseNames.begin(), caseNames.end(),
                      calleeIdent->name) != caseNames.end()) {
            const ChoiceInfo* info = lookupChoiceForType(candidate);
            return info && info->variants.contains(calleeIdent->name);
        }
        return treeDeclaresAll();
    }
    if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(expr)) {
        const std::string expectedName = arrayExpr->isVec    ? "Vec"
                                         : arrayExpr->isSet  ? "Set"
                                         : arrayExpr->isMap  ? "Map"
                                                             : "Array";
        return candidate.name == expectedName && treeDeclaresAll();
    }
    return treeDeclaresAll();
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
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        return std::any_of(
            call->args.begin(), call->args.end(),
            [this](std::unique_ptr<Expr>& arg) {
                return deferredBareCaseSelfDetermining(arg.get());
            });
    }
    if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(expr)) {
        return std::any_of(
            arrayExpr->elements.begin(), arrayExpr->elements.end(),
            [this](std::unique_ptr<Expr>& element) {
                return deferredBareCaseSelfDetermining(element.get());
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
                       candidate.describe() +
                       "` from the other arguments or the expected "
                       "result. Hint: pass a `" +
                       candidate.describe() + "` value here, or make the "
                       "other arguments and the expected result " +
                       (ownerType.empty()
                            ? "one of those choices"
                            : "`" + ownerType + "`") +
                       " so the case is constructed where that type is "
                       "expected.";
        } else {
            const bool collection = context == "collection";
            message += collection
                ? ", but the other elements produce `"
                : ", but the other branches produce `";
            message += candidate.describe() +
                       "`. Hint: make this " +
                       (collection ? "element" : "branch") +
                       " produce `" + candidate.describe() + "`";
            if (const ChoiceInfo* candidateInfo =
                    lookupChoiceForType(candidate)) {
                message += " (its cases are " +
                           joinNames(candidateInfo->variantOrder) + ")";
            }
            message += collection ? ", or change the other elements to "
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
    // sibling choices both declare the case): the ordinary
    // no-expected-type analysis, CAT0116 tutor included.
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
    for (const size_t i : pending) {
        const ResolvedType resolved =
            resolveDeferredBareCase(tails[i], candidates, context);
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
        type.params[1].name == "ArenaError" &&
        type.params[1].params.empty() &&
        type.params[1].viewKind.empty();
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
            "Type `" + type.describe() +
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
            // Staged by name (Setya, 2026-12-23): not a value and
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
