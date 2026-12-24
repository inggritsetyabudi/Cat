#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace claw::frontend {

using namespace sema_detail;

std::shared_ptr<Symbol> SemanticAnalyzer::lookupSymbol(const std::string& name) const {
    return const_cast<ScopeTree&>(scopes).lookup(name);
}

std::optional<size_t> SemanticAnalyzer::resolveViewSourceParam(const Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }

    if (dynamic_cast<const StringExpr*>(expr)) {
        return std::optional<size_t>(SIZE_MAX);
    }

    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        // `None` carries no borrow payload: like a string
        // literal it borrows no owner, so a function returning
        // `None` on one path and `Some(view)` on another has
        // the view's source.
        if (ident->name == "None") {
            const auto ctor = analysisResult.choiceConstructors.find(expr);
            if (ctor != analysisResult.choiceConstructors.end() &&
                isBorrowedSpanMaybeType(ctor->second.resultType)) {
                return std::optional<size_t>(SIZE_MAX);
            }
            if (ctor != analysisResult.choiceConstructors.end() &&
                isBorrowedStrMaybeType(ctor->second.resultType)) {
                return std::optional<size_t>(SIZE_MAX);
            }
        }
        const auto sym = lookupSymbol(ident->name);
        if (sym && sym->kind == SymbolKind::Variable) {
            if (sym->isStatic) {
                return std::optional<size_t>(SIZE_MAX);
            }
            if (sym->viewSourceAmbiguous) {
                currentViewReturnSourceProven = false;
            }
            return sym->viewSourceParamIndex;
        }
        return std::nullopt;
    }

    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return resolveViewSourceParam(member->object.get());
    }

    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return resolveViewSourceParam(index->object.get());
    }

    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return resolveViewSourceParam(borrow->target.get());
    }

    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        const auto tail = [&](const BlockStmt* block) -> const Expr* {
            if (!block || block->statements.empty()) return nullptr;
            const auto* stmt = dynamic_cast<const ExprStmt*>(block->statements.back().get());
            return stmt ? stmt->expr.get() : nullptr;
        };
        const auto a = resolveViewSourceParam(tail(ifExpr->thenBlock.get()));
        const auto b = resolveViewSourceParam(tail(ifExpr->elseBlock.get()));
        if (!a.has_value() || !b.has_value()) return std::nullopt;
        // A static branch (`None`, a literal) borrows no owner,
        // so it merges with the other branch's source.
        if (*a == SIZE_MAX) return b;
        if (*b == SIZE_MAX) return a;
        return a == b ? a : std::nullopt;
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        std::optional<size_t> common;
        for (const auto& branch : pickExpr->branches) {
            if (!branch.body || branch.body->statements.empty()) return std::nullopt;
            const auto* stmt = dynamic_cast<const ExprStmt*>(branch.body->statements.back().get());
            const auto source = stmt ? resolveViewSourceParam(stmt->expr.get()) : std::nullopt;
            if (!source.has_value()) return std::nullopt;
            if (*source == SIZE_MAX) continue;
            if (!common.has_value()) common = source; else if (*common != *source) return std::nullopt;
        }
        return common.value_or(SIZE_MAX);
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // Carrier constructors pass the payload's source
        // through: `Some(self.values.span())` borrows exactly
        // what the span borrows, and `Fail(...)` carries only
        // the owned error, so it borrows no owner. Only the
        // builtin Maybe/Result carriers unwrap; a user choice
        // may not store a borrowed payload at all.
        const auto ctor = analysisResult.choiceConstructors.find(expr);
        if (ctor != analysisResult.choiceConstructors.end() &&
            (isBorrowedSpanMaybeType(ctor->second.resultType) ||
             isBorrowedStrMaybeType(ctor->second.resultType) ||
             isBorrowedArenaResultType(ctor->second.resultType))) {
            if ((ctor->second.variantName == "Some" ||
                 ctor->second.variantName == "Ok") &&
                call->args.size() == 1) {
                return resolveViewSourceParam(call->args.front().get());
            }
            if (ctor->second.variantName == "Fail") {
                return std::optional<size_t>(SIZE_MAX);
            }
            return std::nullopt;
        }

        const FunctionSignature* signature = nullptr;
        std::optional<MethodSignature> methodSignature;

        if (auto* calleeIdent = dynamic_cast<const IdentExpr*>(call->callee.get())) {
            signature = lookupFunctionSignature(calleeIdent->name);
        } else if (auto* member = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
                const auto sym = lookupSymbol(objectIdent->name);
                if (sym && sym->kind == SymbolKind::Module && sym->moduleInfo) {
                    const auto exported = sym->moduleInfo->exportedItems.find(member->member);
                    if (exported != sym->moduleInfo->exportedItems.end() &&
                        exported->second.kind == SymbolKind::Function &&
                        exported->second.functionSignature.has_value()) {
                        signature = &*exported->second.functionSignature;
                    }
                }
            }

            if (!signature) {
                methodSignature = lookupMethodSignature(call->callee.get());
                if (methodSignature.has_value()) {
                    if (methodSignature->viewReturnFromReceiver) {
                        return resolveViewSourceParam(member->object.get());
                    }
                    if (methodSignature->viewReturnSourceArg.has_value()) {
                        const size_t sourceIndex = *methodSignature->viewReturnSourceArg;
                        if (sourceIndex < call->args.size()) {
                            return resolveViewSourceParam(call->args[sourceIndex].get());
                        }
                    }
                    // A user or contract method records its
                    // source counting `self` as parameter 0:
                    // 0 borrows the receiver, k > 0 borrows
                    // explicit argument k - 1, SIZE_MAX is a
                    // static return. Forwarding that result
                    // (`return h.view()`, including through a
                    // generic bound) keeps the same owner.
                    const auto methodSource =
                        methodSignature->function.viewReturnSourceParam;
                    if (methodSource.has_value() &&
                        !methodSignature->function.viewReturnSourceProven) {
                        currentViewReturnSourceProven = false;
                    }
                    if (methodSource.has_value()) {
                        if (*methodSource == SIZE_MAX) {
                            return std::optional<size_t>(SIZE_MAX);
                        }
                        if (*methodSource == 0) {
                            return resolveViewSourceParam(member->object.get());
                        }
                        if (*methodSource - 1 < call->args.size()) {
                            return resolveViewSourceParam(
                                call->args[*methodSource - 1].get());
                        }
                        return std::nullopt;
                    }
                }
            }
        }

        if (!signature) {
            return std::nullopt;
        }

        const std::optional<size_t> sourceParam =
            (signature->returnType.isView() || signature->returnType.name == "Span" ||
             (isBorrowedStrMaybeType(signature->returnType) || isBorrowedSpanMaybeType(signature->returnType) || isBorrowedArenaResultType(signature->returnType)))
            ? signature->viewReturnSourceParam
            : (typeContainsScopeName(signature->returnType) ? signature->scopeReturnSourceParam : std::nullopt);
        if (!sourceParam.has_value()) {
            return std::nullopt;
        }
        if (!signature->viewReturnSourceProven) {
            currentViewReturnSourceProven = false;
        }
        const size_t sourceIndex = *sourceParam;
        if (sourceIndex == SIZE_MAX) {
            return std::optional<size_t>(SIZE_MAX);
        }
        if (sourceIndex >= call->args.size()) {
            return std::nullopt;
        }
        return resolveViewSourceParam(call->args[sourceIndex].get());
    }

    return std::nullopt;
}

void SemanticAnalyzer::updateViewSource(Symbol& sym, const Expr* value) {
    const std::optional<size_t> next = resolveViewSourceParam(value);
    if (conditionalDepth == 0) {
        sym.viewSourceParamIndex = next;
        sym.viewSourceAmbiguous = false;
        return;
    }
    const std::optional<size_t> old = sym.viewSourceParamIndex;
    if (!old.has_value() || !next.has_value()) {
        // One path's source is unknown; keep it unknown rather
        // than claiming the known path's parameter.
        sym.viewSourceParamIndex.reset();
        sym.viewSourceAmbiguous = false;
        return;
    }
    if (*old == SIZE_MAX || *next == SIZE_MAX) {
        // Static on one path, borrowed on the other: the
        // borrowed parameter is the only owner to bind.
        if (*old == SIZE_MAX && *next != SIZE_MAX) {
            sym.viewSourceParamIndex = next;
        }
        return;
    }
    if (*old != *next) {
        sym.viewSourceAmbiguous = true;
    }
}

bool SemanticAnalyzer::canBorrowAsView(const ResolvedType& from, const ResolvedType& to) const {
    if (!to.isView()) {
        return false;
    }

    if (from.isOpaqueExternal() || to.isOpaqueExternal()) {
        return false;
    }

    if (from.isUnknown() || to.isUnknown()) {
        return true;
    }

    if (!(from.isOwned() || from.isView())) {
        return false;
    }

    // Nominal identity decides, not spelling: a value whose type
    // is spelled with the defining module's name borrows as the
    // import alias of the same declaration, and a same-spelled
    // type from another module does not.
    const bool sameNominal =
        !from.nominalIdentity.empty() && !to.nominalIdentity.empty()
            ? from.nominalIdentity == to.nominalIdentity
            : from.name == to.name;
    if (!sameNominal || from.params.size() != to.params.size()) {
        return false;
    }
    if (!to.scopeName.empty() && !from.scopeName.empty() && from.scopeName != to.scopeName) {
        return false;
    }

    for (size_t i = 0; i < from.params.size(); ++i) {
        if (!sameType(from.params[i], to.params[i])) {
            return false;
        }
    }

    if (!to.viewScope.empty()) {
        if (from.isView() && !from.viewScope.empty() && from.viewScope != to.viewScope) {
            return false;
        }
    } else if (from.isView() && !from.viewScope.empty()) {
        return to.viewKind == "ref";
    }

    if (from.isOwned()) {
        return true;
    }

    if (from.viewKind == to.viewKind) {
        return true;
    }

    return from.viewKind == "ref mut" && to.viewKind == "ref";
}

bool SemanticAnalyzer::canPassArgumentType(Expr* expr, const ResolvedType& from, const ResolvedType& to) const {
    if (from.isOpaqueExternal() || to.isOpaqueExternal()) {
        return false;
    }

    if (canAssignType(from, to)) {
        return true;
    }

    if (from.isView() && !from.viewScope.empty() && to.isView() && to.viewScope.empty() && to.viewKind == "ref") {
        return true;
    }

    if (!to.isView() || !canBorrowAsView(from, to)) {
        return false;
    }

    if (to.viewKind != "ref mut") {
        return true;
    }

    if (from.isView()) {
        return from.viewKind == "ref mut";
    }

    return canBorrowExprAsRefMut(expr);
}

bool SemanticAnalyzer::canBorrowExprAsRefMut(const Expr* expr) const {
    if (!expr) {
        return false;
    }

    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        const auto sym = lookupSymbol(ident->name);
        if (!sym || sym->kind != SymbolKind::Variable) {
            return false;
        }
        if (sym->type.isView()) {
            return sym->type.viewKind == "ref mut";
        }
        // A `var` scalar is mutable storage just like a `var` shape:
        // `ref mut x` for `var x: Int32` and `ref mut m.value` for a
        // scalar field are the same borrow. A `var` Array[T, N] is
        // mutable storage too (replace and indexed stores write its
        // elements in place); tuple and range stay excluded.
        const bool plainScalar = sym->type.isPlain() &&
            (isNumericTypeName(sym->type.name) || sym->type.name == "Bool" ||
             sym->type.name == "Char");
        return sym->isMutable &&
            (sym->type.isOwned() || plainScalar || sym->type.name == "Array");
    }

    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        if (const auto* objectType = lookupExprType(member->object.get())) {
            if (objectType->isView()) {
                return objectType->viewKind == "ref mut";
            }
        }

        if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Variable && sym->isMutable && sym->type.isOwned()) {
                return true;
            }
        }

        return canBorrowExprAsRefMut(member->object.get());
    }

    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        if (const auto* objectType = lookupExprType(index->object.get())) {
            if (objectType->name == "Vec") {
                return false;
            }
            if (objectType->isView()) {
                return objectType->viewKind == "ref mut";
            }
        }

        if (auto* objectIdent = dynamic_cast<const IdentExpr*>(index->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Variable && sym->isMutable && sym->type.name == "Array") {
                return true;
            }
        }

        return canBorrowExprAsRefMut(index->object.get());
    }

    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return borrow->isMutable && canBorrowExprAsRefMut(borrow->target.get());
    }

    return false;
}

bool SemanticAnalyzer::isRawAddressType(const ResolvedType& type) const {
    return isRawAddressTypeName(type.name);
}

void SemanticAnalyzer::defineVariable(
    const std::string& name,
    const ResolvedType& type,
    bool isMutable,
    const std::string& duplicateMessage,
    const SourceSpan& duplicateSpan,
    std::optional<size_t> viewSourceParamIndex,
    BindingStmt* bindingDecl,
    std::string* backendBindingKeyOut) {
    auto sym = std::make_shared<Symbol>();
    sym->name = name;
    sym->kind = SymbolKind::Variable;
    sym->isMutable = isMutable;
    sym->type = type;
    sym->bindingDecl = bindingDecl;
    sym->viewSourceParamIndex = viewSourceParamIndex;
    sym->declaredNamedScopes = activeNamedScopes;
    sym->lexicalDepth = lexicalScopeDepth;

    // Every local binding that reaches the backend gets a unique identity,
    // not only bindings shadowing a visible outer name: same-name bindings
    // in disjoint branches are distinct objects, and name-only identity
    // would collide in MIR/LIR consumers keyed by binding identity.
    if (bindingDecl != nullptr || backendBindingKeyOut != nullptr) {
        sym->backendBindingKey = "$local.binding." + std::to_string(nextLocalBindingIdentity++);
        if (bindingDecl != nullptr) {
            if (!bindingDecl->tuplePattern) {
                bindingDecl->backendBindingKey = sym->backendBindingKey;
            }
        }
    }

    if (backendBindingKeyOut != nullptr) {
        *backendBindingKeyOut = sym->backendBindingKey;
    }

    if (name == "_") {
        // `_` never binds a name (PRD): it discards the value, may be
        // repeated in one scope, and cannot be referred to. The backend
        // binding key above still identifies the discarded slot.
        return;
    }

    if (!scopes.define(name, sym)) {
        reportError(duplicateSpan, duplicateMessage, "CAT0105");
    }
}

bool SemanticAnalyzer::isConditionLike(const ResolvedType& type) const {
    // Auto-deref: `if flag` over a `ref Bool` reads through.
    const ResolvedType derefed = autoDerefScalarType(type);
    return type.isUnknown() || (derefed.isPlain() && derefed.name == "Bool");
}

bool SemanticAnalyzer::blockDefinitelyTerminates(const BlockStmt* block) const {
    for (const auto& stmt : block->statements) {
        if (stmtDefinitelyTerminates(stmt.get())) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::stmtDefinitelyTerminates(const Stmt* stmt) const {
    if (dynamic_cast<const ReturnStmt*>(stmt) || dynamic_cast<const StopStmt*>(stmt) || dynamic_cast<const SkipStmt*>(stmt)) {
        return true;
    }

    if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
        const auto* valueType = binding->value ? lookupExprType(binding->value.get()) : nullptr;
        return valueType && valueType->name == "Never";
    }

    if (const auto* assignment = dynamic_cast<const AssignStmt*>(stmt)) {
        const auto* valueType = assignment->value ? lookupExprType(assignment->value.get()) : nullptr;
        return valueType && valueType->name == "Never";
    }

    if (auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        if (auto* ifExpr = dynamic_cast<const IfExpr*>(exprStmt->expr.get())) {
            return ifExpr->elseBlock && blockDefinitelyTerminates(ifExpr->thenBlock.get()) &&
                   blockDefinitelyTerminates(ifExpr->elseBlock.get());
        }
        if (auto* pickExpr = dynamic_cast<const PickExpr*>(exprStmt->expr.get())) {
            return !pickExpr->branches.empty() && std::all_of(
                pickExpr->branches.begin(),
                pickExpr->branches.end(),
                [&](const PickBranch& branch) { return blockDefinitelyTerminates(branch.body.get()); });
        }
        const auto* exprType = lookupExprType(exprStmt->expr.get());
        return exprType && exprType->name == "Never";
    }

    if (auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        return ifStmt->elseBlock && blockDefinitelyTerminates(ifStmt->thenBlock.get()) &&
               blockDefinitelyTerminates(ifStmt->elseBlock.get());
    }

    if (auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        if (pick->branches.empty()) {
            return false;
        }

        for (const auto& branch : pick->branches) {
            if (!blockDefinitelyTerminates(branch.body.get())) {
                return false;
            }
        }
        return true;
    }

    if (auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        return blockDefinitelyTerminates(raw->body.get());
    }

    if (auto* scopeStmt = dynamic_cast<const ScopeStmt*>(stmt)) {
        return blockDefinitelyTerminates(scopeStmt->body.get());
    }

    return false;
}

} // namespace claw::frontend
