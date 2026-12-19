#include "semantic/type_checking/sema/sema_internal.h"
#include "semantic/type_checking/numeric_literals.h"

#include "frontend/ast/ast.h"

#include <cstddef>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

void SemanticAnalyzer::analyzeBlock(BlockStmt* block) {
    for (size_t i = 0; i < block->statements.size(); ++i) {
        Stmt* stmt = block->statements[i].get();
        analyzeStmt(stmt);
        if (i + 1 < block->statements.size()) {
            warnNonTailValueExpression(stmt);
        }
    }
}

ResolvedType SemanticAnalyzer::analyzeBlockValue(BlockStmt* block, const ResolvedType* expectedType) {
    if (!block) {
        return makePlainType("Unit");
    }

    for (size_t i = 0; i < block->statements.size(); ++i) {
        Stmt* stmt = block->statements[i].get();
        if (i + 1 == block->statements.size()) {
            if (auto* tail = dynamic_cast<ExprStmt*>(stmt)) {
                return tail->expr
                    ? analyzeExpr(tail->expr.get(), expectedType, false, true)
                    : makePlainType("Unit");
            }
        }

        analyzeStmt(stmt);
        warnNonTailValueExpression(stmt);
        if (stmtDefinitelyTerminates(stmt)) {
            return makePlainType("Never");
        }
    }

    return makePlainType("Unit");
}

void SemanticAnalyzer::validateInferredIntegerLiteral(const Expr* expr, const std::string& targetName) {
    const auto* integerExpr = dynamic_cast<const IntExpr*>(expr);
    if (!integerExpr) {
        return;
    }

    const auto literal = parseIntegerLiteralText(integerExpr->value);
    if (literal.valid && literal.suffix.empty() &&
        !integerLiteralFitsTarget(literal.magnitude, targetName, target)) {
        reportError(
            integerExpr,
            "Integer literal '" + literal.magnitude + "' does not fit target type " + targetName + ".");
    }
}

ResolvedType SemanticAnalyzer::unifyBranchTypes(
    const AstNode* owner,
    const std::vector<ResolvedType>& branchTypes,
    const ResolvedType* expectedType,
    std::string_view construct) {
    bool hasValueBranch = false;
    ResolvedType commonType = makeUnknownType();

    const auto branchValue = [&](size_t index) -> const Expr* {
        const BlockStmt* block = nullptr;
        if (const auto* ifExpr = dynamic_cast<const IfExpr*>(owner)) {
            block = index == 0 ? ifExpr->thenBlock.get() : ifExpr->elseBlock.get();
        } else if (const auto* pickExpr = dynamic_cast<const PickExpr*>(owner)) {
            if (index < pickExpr->branches.size()) {
                block = pickExpr->branches[index].body.get();
            }
        }
        if (!block || block->statements.empty()) {
            return nullptr;
        }
        const auto* tail = dynamic_cast<const ExprStmt*>(block->statements.back().get());
        return tail ? tail->expr.get() : nullptr;
    };

    for (size_t branchIndex = 0; branchIndex < branchTypes.size(); ++branchIndex) {
        const auto& branchType = branchTypes[branchIndex];
        if (!expectedType && isIntegerLiteralType(branchType)) {
            validateInferredIntegerLiteral(branchValue(branchIndex), "Int32");
        }
        if (branchType.name == "Never") {
            continue;
        }
        if (branchType.isOpaqueExternal()) {
            return makeUnknownType();
        }

        if (expectedType) {
            const bool compatible = expectedType->isView()
                ? canBorrowAsView(branchType, *expectedType)
                : canAssignType(branchType, *expectedType);
            if (!compatible) {
                reportError(
                    owner,
                    "Branch type mismatch in " + std::string(construct) + ": expected " +
                        expectedType->describeWithOrigin() + ", got " + branchType.describeWithOrigin() + ".");
            }
            commonType = *expectedType;
            hasValueBranch = true;
            continue;
        }

        ResolvedType candidate = normalizeInferredLiteralType(branchType);
        if (!hasValueBranch || commonType.isUnknown()) {
            commonType = candidate;
            hasValueBranch = true;
            continue;
        }

        if (sameType(commonType, candidate)) {
            continue;
        }
        if (canAssignType(candidate, commonType)) {
            continue;
        }
        if (canAssignType(commonType, candidate)) {
            commonType = candidate;
            continue;
        }

        reportError(
            owner,
            "Incompatible branch types in " + std::string(construct) + ": " +
                commonType.describe() + " and " + candidate.describe() + ".");
        commonType = makeUnknownType();
    }

    return hasValueBranch ? commonType : makePlainType("Never");
}

void SemanticAnalyzer::applyBlockTailType(BlockStmt* block, const ResolvedType& type) {
    if (!block || block->statements.empty() || type.name == "Never" || type.isUnknown()) {
        return;
    }
    auto* tail = dynamic_cast<ExprStmt*>(block->statements.back().get());
    if (!tail || !tail->expr) {
        return;
    }
    const auto* actualType = lookupExprType(tail->expr.get());
    if (actualType && (isNumericLiteralType(*actualType) || canAssignType(*actualType, type))) {
        analysisResult.exprTypes[tail->expr.get()] = type;
    }
}

bool SemanticAnalyzer::analyzeTuplePickPattern(
    const PickPattern* pattern,
    const ResolvedType& type,
    const std::string& path) {
    if (!pattern) {
        return true;
    }

    if (pattern->kind == PickPatternKind::Tuple) {
        if (type.name != "Tuple") {
            reportError(
                pattern->span,
                "Tuple pick pattern at " + path + " requires a tuple value, got " + type.describe() + ".");
            return false;
        }
        if (!isPlainTupleDestructuringField(type)) {
            reportError(
                pattern->span,
                "Tuple pick patterns currently support only plain, concrete, non-view fields; got " +
                    type.describe() + ".");
            return false;
        }
        if (pattern->elements.size() != type.params.size()) {
            reportError(
                pattern->span,
                "Tuple pick pattern at " + path + " expects " + std::to_string(pattern->elements.size()) +
                    (pattern->elements.size() == 1 ? " field, but the tuple has " : " fields, but the tuple has ") + std::to_string(type.params.size()) + ".");
            return false;
        }

        bool valid = true;
        for (size_t i = 0; i < pattern->elements.size(); ++i) {
            const std::string childPath = path + "." + std::to_string(i);
            const bool childValid = analyzeTuplePickPattern(pattern->elements[i].get(), type.params[i], childPath);
            valid = childValid && valid;
        }
        return valid;
    }

    if (!isPlainTupleDestructuringField(type)) {
        reportError(
            pattern->span,
            "Tuple pick patterns currently support only plain, concrete, non-view fields; element " + path +
                " has type " + type.describe() + ".");
        return false;
    }

    return true;
}

bool SemanticAnalyzer::preparePickBindingBranch(
    PickBranch& branch,
    Expr* scrutinee,
    const ResolvedType& pickedType) {
    if (branch.tag == "_" || branch.tuplePattern) {
        return false;
    }
    if (pickedType.isUnknown() || pickedType.isOpaqueExternal()) {
        return false;
    }
    if (lookupChoiceForType(pickedType) != nullptr) {
        // Choice scrutinee: the tag names a variant, handled by the
        // ordinary variant path (including unknown-variant errors).
        return false;
    }
    if (!branch.bindings.empty()) {
        reportError(
            branch.span,
            "Pick branch '" + branch.tag + "(...)' is a choice variant pattern, but the "
            "picked value has type " + pickedType.describeWithOrigin() +
                ", whose variants are not visible here. Hint: if it is a choice from "
                "another module, import that choice type by name first; otherwise bind "
                "the whole value with a lowercase name, "
                "for example `value { ... }`, or use the '_' catch-all.");
        return true;
    }
    if (branch.tag == "true" || branch.tag == "false") {
        reportError(
            branch.span,
            "'" + branch.tag + "' is a Bool literal and cannot be used as a name. "
            "Choose a different binding name, for example 'is_" + branch.tag + "'.");
        return true;
    }
    if (!startsWithLowercase(branch.tag)) {
        reportError(
            branch.span,
            "Pick branch '" + branch.tag + "' is a choice variant pattern, but the picked "
            "value has type " + pickedType.describeWithOrigin() +
                ", whose variants are not visible here. Hint: if it is a choice from "
                "another module, import that choice type by name first; otherwise bind "
                "the whole value with a lowercase name, "
                "for example `value { ... }`, or use the '_' catch-all.");
        return true;
    }
    const auto* scrutineeIdent = dynamic_cast<const IdentExpr*>(scrutinee);
    if (!scrutineeIdent) {
        reportError(
            branch.span,
            "Binding pick branch '" + branch.tag +
                "' needs the picked value in a named variable so it can be moved or copied "
                "exactly once. Hint: bind the picked value to a local first, for example "
                "`val value = ...` then `pick value { " +
                branch.tag + " { ... } }`.");
        return true;
    }
    if (!branch.body) {
        return true;
    }
    // Rewrite `pick x { y { body } }` to the catch-all branch with
    // `val y = x` first in the body: plain values copy, owned values
    // move, and every later pass (ownership, MIR, admission) sees the
    // ordinary binding it already knows how to handle.
    auto binding = std::make_unique<BindingStmt>();
    binding->span = branch.span;
    binding->isMutable = false;
    binding->name = branch.tag;
    auto source = std::make_unique<IdentExpr>();
    source->span = branch.span;
    source->name = scrutineeIdent->name;
    binding->value = std::move(source);
    branch.body->statements.insert(
        branch.body->statements.begin(), std::move(binding));
    branch.tag = "_";
    return true;
}

void SemanticAnalyzer::bindTuplePickPattern(PickPattern* pattern, const ResolvedType& type) {
    if (!pattern) {
        return;
    }

    if (pattern->kind == PickPatternKind::Tuple) {
        for (size_t i = 0; i < pattern->elements.size(); ++i) {
            bindTuplePickPattern(pattern->elements[i].get(), type.params[i]);
        }
    } else if (pattern->kind == PickPatternKind::Binding) {
        defineVariable(
            pattern->name,
            type,
            false,
            "Duplicate pick binding: " + pattern->name,
            pattern->span,
            std::nullopt,
            nullptr,
            &pattern->backendBindingKey);
    }
}

} // namespace claw::frontend
