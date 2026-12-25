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
            scopes.restoreScope(record.scope);
            lexicalScopeDepth = record.lexicalDepth;
            conditionalDepth = record.conditionalDepth;
            rawDepth = record.rawDepth;
            statementCallPending = false;
            const ResolvedType result = analyzeExpr(record.expr, expected);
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
                scopes.restoreScope(record.scope);
                lexicalScopeDepth = record.lexicalDepth;
                conditionalDepth = record.conditionalDepth;
                rawDepth = record.rawDepth;
                analyzeExpr(arg.get());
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
