#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

namespace claw::frontend {

using namespace sema_detail;

SemanticAnalyzer::SemanticAnalyzer(std::vector<ImportedBinding> importedBindings, TargetSpec target,
                                   std::string edition)
    : importedBindings(std::move(importedBindings)), target(std::move(target)) {
    if (const auto languageVersion =
            compat::editionLanguageVersion(edition)) {
        compatEdition = std::move(edition);
        compatLanguageVersion = *languageVersion;
    }
}

const std::vector<Diagnostic>& SemanticAnalyzer::warnings() const {
    return semanticWarnings;
}

const AnalysisResult& SemanticAnalyzer::result() const {
    return analysisResult;
}

const ResolvedType* SemanticAnalyzer::lookupExprType(const Expr* expr) const {
    const auto it = analysisResult.exprTypes.find(expr);
    return it != analysisResult.exprTypes.end() ? &it->second : nullptr;
}

bool SemanticAnalyzer::isPlaceExpression(const Expr* expr) const {
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        return analysisResult.choiceConstructors.find(ident) == analysisResult.choiceConstructors.end();
    }
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return isPlaceExpression(member->object.get());
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return isPlaceExpression(index->object.get());
    }
    // Current AST forms other than identifiers and projections are rvalues.
    return false;
}

const FunctionSignature* SemanticAnalyzer::lookupFunctionSignature(const FnDecl* fn) const {
    const auto it = analysisResult.functionSignatures.find(fn);
    return it != analysisResult.functionSignatures.end() ? &it->second : nullptr;
}

const FunctionSignature* SemanticAnalyzer::lookupFunctionSignature(const std::string& name) const {
    const auto it = analysisResult.functionsByName.find(name);
    return it != analysisResult.functionsByName.end() ? &it->second : nullptr;
}

const FunctionSignature* SemanticAnalyzer::lookupCallableSignature(const Expr* callee) const {
    // A per-call-site signature specialized at this call's
    // instantiation wins over the declaration summary: its
    // return may-set is the exact subset the resolved
    // implementations return.
    if (const auto specialized =
            analysisResult.callFunctionSignatures.find(callee);
        specialized != analysisResult.callFunctionSignatures.end()) {
        return &specialized->second;
    }
    if (auto* ident = dynamic_cast<const IdentExpr*>(callee)) {
        return lookupFunctionSignature(ident->name);
    }

    if (auto* member = dynamic_cast<const MemberExpr*>(callee)) {
        if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Module && sym->moduleInfo) {
                const auto exported = sym->moduleInfo->exportedItems.find(member->member);
                if (exported != sym->moduleInfo->exportedItems.end() &&
                    exported->second.kind == SymbolKind::Function &&
                    exported->second.functionSignature.has_value()) {
                    return &*exported->second.functionSignature;
                }
            } else if (sym && (sym->kind == SymbolKind::Shape || sym->kind == SymbolKind::Choice)) {
                const std::string qualifiedName = objectIdent->name + "." + member->member;
                return lookupFunctionSignature(qualifiedName);
            }
            if (!sym) {
                // Ownership and MIR lowering run after analyze() has
                // exited the module scope, so the scope lookup above
                // finds nothing there. The imported bindings persist
                // for exactly this post-analysis resolution; without
                // it a qualified module call loses its identity.
                for (const auto& binding : importedBindings) {
                    if (binding.name != objectIdent->name ||
                        binding.kind != SymbolKind::Module || !binding.moduleInfo) {
                        continue;
                    }
                    const auto exported =
                        binding.moduleInfo->exportedItems.find(member->member);
                    if (exported != binding.moduleInfo->exportedItems.end() &&
                        exported->second.kind == SymbolKind::Function &&
                        exported->second.functionSignature.has_value()) {
                        return &*exported->second.functionSignature;
                    }
                }
                // Same post-analysis gap for a static method call
                // on an imported shape (`LeftPoint.new(...)`): the
                // exported method registered in functionsByName
                // under the imported name persists, identity and
                // all, after the module scope is gone.
                const std::string qualifiedName =
                    objectIdent->name + "." + member->member;
                if (const auto* signature = lookupFunctionSignature(qualifiedName)) {
                    return signature;
                }
            }
        }
    }

    return nullptr;
}

const FunctionSignature* SemanticAnalyzer::lookupOperatorSignature(
    const Expr* expr) const {
    const auto recorded =
        analysisResult.callOperatorSignatures.find(expr);
    return recorded != analysisResult.callOperatorSignatures.end()
        ? &recorded->second
        : nullptr;
}

const ShapeInfo* SemanticAnalyzer::lookupShape(const std::string& name) const {
    const auto it = analysisResult.shapesByName.find(name);
    if (it != analysisResult.shapesByName.end()) {
        return &it->second;
    }

    const std::string canonical = canonicalTypeName(name);
    if (canonical != name) {
        const auto canonicalIt = analysisResult.shapesByName.find(canonical);
        if (canonicalIt != analysisResult.shapesByName.end()) {
            return &canonicalIt->second;
        }
    }

    return nullptr;
}

const ShapeInfo* SemanticAnalyzer::lookupShapeForType(const ResolvedType& type) const {
    if (!type.nominalIdentity.empty()) {
        const auto it = analysisResult.shapesByIdentity.find(type.nominalIdentity);
        return it != analysisResult.shapesByIdentity.end() ? &it->second : nullptr;
    }
    return lookupShape(type.name);
}

const ChoiceInfo* SemanticAnalyzer::lookupChoiceForType(const ResolvedType& type) const {
    if (!type.nominalIdentity.empty()) {
        const auto it = analysisResult.choicesByIdentity.find(type.nominalIdentity);
        return it != analysisResult.choicesByIdentity.end() ? &it->second : nullptr;
    }
    return lookupChoice(type.name);
}

std::optional<MethodSignature> SemanticAnalyzer::lookupMethodSignature(const Expr* callee,
    std::optional<size_t> argCount) const {
    // A signature recorded during analysis wins: it was resolved
    // with the generic bounds of the enclosing definition active,
    // which no longer exist when ownership/MIR ask afterwards.
    const auto recorded = analysisResult.callMethodSignatures.find(callee);
    if (recorded != analysisResult.callMethodSignatures.end()) {
        return recorded->second;
    }
    auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return std::nullopt;
    }
    // A closure field wins over a same-named method in call
    // position: sema typed the callee with the field's `fn(A) -> R`
    // signature, so ownership and MIR must not re-resolve it as the
    // method. A genuine method callee is typed unknown, never Fn.
    if (const auto* calleeType = lookupExprType(callee);
        calleeType && calleeType->name == "Fn" && !calleeType->params.empty()) {
        return std::nullopt;
    }

    if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
        const auto sym = lookupSymbol(objectIdent->name);
        if (sym && sym->kind == SymbolKind::Module) {
            return std::nullopt;
        }
    }

    const auto* receiverType = lookupExprType(member->object.get());
    if (!receiverType) {
        return std::nullopt;
    }

    return lookupMethodSignature(*receiverType, member->member, argCount);
}

const ChoiceInfo* SemanticAnalyzer::lookupChoice(const std::string& name) const {
    const auto it = analysisResult.choicesByName.find(name);
    if (it != analysisResult.choicesByName.end()) {
        return &it->second;
    }

    const std::string canonical = canonicalTypeName(name);
    if (canonical != name) {
        const auto canonicalIt = analysisResult.choicesByName.find(canonical);
        if (canonicalIt != analysisResult.choicesByName.end()) {
            return &canonicalIt->second;
        }
    }

    return nullptr;
}

const TargetSpec& SemanticAnalyzer::targetSpec() const {
    return target;
}

void SemanticAnalyzer::reportError(const std::string& msg, const char* code) {
    Diagnostic diagnostic{"semantic", msg, {}};
    diagnostic.code = code;
    diagnostics.push_back(std::move(diagnostic));
}

void SemanticAnalyzer::reportError(const SourceSpan& span, const std::string& msg, const char* code) {
    Diagnostic diagnostic{"semantic", msg, span};
    diagnostic.code = code;
    diagnostics.push_back(std::move(diagnostic));
}

void SemanticAnalyzer::reportError(const AstNode* node, const std::string& msg, const char* code) {
    reportError(node ? node->span : SourceSpan{}, msg, code);
}

void SemanticAnalyzer::reportWarning(const AstNode* node, const std::string& msg, const char* code) {
    reportWarning(node ? node->span : SourceSpan{}, msg, code);
}

void SemanticAnalyzer::reportWarning(const SourceSpan& span, const std::string& msg, const char* code) {
    Diagnostic diagnostic{"semantic", msg, span};
    diagnostic.severity = DiagnosticSeverity::Warning;
    diagnostic.code = code;
    semanticWarnings.push_back(std::move(diagnostic));
}

void SemanticAnalyzer::warnNonTailValueExpression(const Stmt* stmt, bool isDiscardedTail) {
    const auto* expressionStmt = dynamic_cast<const ExprStmt*>(stmt);
    if (!expressionStmt || !expressionStmt->expr) {
        return;
    }

    const Expr* expr = expressionStmt->expr.get();
    const auto* type = lookupExprType(expr);
    if (!type || type->isUnknown() || type->isOpaqueExternal() || typeIsMustUse(*type)) {
        return;
    }

    if (projectsFromOwnedTemporary(*this, expr)) {
        reportError(
            expressionStmt,
            "Cannot discard an expression projected from an owned temporary because its owner cannot be safely destroyed on this path. "
            "Hint: bind the owner to a local variable first, then use the projection.", "CAT0114");
        return;
    }
    if (typeContainsBorrowedStorage(*type) &&
        checkBorrowFromTemporary(
            expr, expressionStmt,
            "Cannot discard a borrowed view whose owner is a temporary. Hint: consume it in the same expression, or bind the owner to a local variable.")) {
        return;
    }
    if (type->name == "Unit" || type->name == "Never") {
        return;
    }

    // A bare-statement Anchor temporary is dropped by the cleanup
    // schedule, so it only warns; as a discarded block tail nothing
    // drops it, so Anchor is rejected there like every owned type.
    if (type->isOwned() && !isPlaceExpression(expr) && !isStaticStringLiteral(expr) &&
        (isDiscardedTail || type->name != "Anchor")) {
        reportError(
            expressionStmt,
            "Cannot discard owned temporary of type `" + type->describeDiagnostic() +
                (isDiscardedTail
                     ? "` as the final expression of a block whose value is discarded. Hint: bind it to a name if you need it, or write "
                       "`val _ = ...` to drop it explicitly."
                     : "` as a bare statement. Hint: bind it to a name if you need it, or write "
                       "`val _ = ...` to drop it explicitly."), "CAT0106");
        return;
    }

    if (isDiscardedTail) {
        return;
    }
    reportWarning(
        expressionStmt,
        "Non-final expression value is ignored; only the final expression in a block returns implicitly.", "CAT0106");
}

} // namespace claw::frontend
