#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace claw::frontend {

using namespace sema_detail;

bool SemanticAnalyzer::checkBorrowFromTemporary(
    const Expr* expr, const AstNode* node,
    const std::string& message, const AstNode* suppressNode) {
    if (!expr ||
        !expressionReturnsBorrowFromOwnedTemporary(*this, expr)) {
        return false;
    }
    // Defer every verdict: the may-set naming the temporary
    // may be the conservative bound-dispatch set, and only
    // per-instantiation specialization (after every body,
    // hence every implementation equation, is known) can
    // prove the temporary is not a source. The recheck
    // reports the identical CAT0114 when it still is one.
    pendingTemporaryBorrows.push_back(
        PendingTemporaryBorrow{expr, node, message, suppressNode});
    return true;
}

void SemanticAnalyzer::recheckPendingTemporaryBorrows() {
    for (const auto& pending : pendingTemporaryBorrows) {
        if (expressionReturnsBorrowFromOwnedTemporary(
                *this, pending.expr)) {
            reportError(pending.node, pending.message, "CAT0114");
        }
    }
    pendingTemporaryBorrows.clear();
}

void SemanticAnalyzer::updateViewSource(Symbol& sym, const Expr* value) {
    const auto next = resolveViewSources(value);
    if (conditionalDepth == 0) {
        sym.viewSources = next;
        return;
    }
    // The assignment may not execute: the carrier may still
    // hold its previous value, so sources union. An unknown
    // side makes the whole set unknown rather than claiming
    // the known side's parameters.
    if (!sym.viewSources.has_value() || !next.has_value()) {
        sym.viewSources.reset();
        return;
    }
    sym.viewSources =
        unionViewSources(std::move(*sym.viewSources), *next);
}

namespace {

// Recursive worker for isPlainCopyType. `visiting` holds the
// nominal types on the current path: a plain aggregate cannot
// contain itself without an owned indirection (Vec, Anchor,
// ...), which already answers false, so a revisit is a
// declaration cycle and answers false conservatively instead
// of recursing forever.
bool isPlainCopyTypeInner(
    const SemanticAnalyzer& sema, const ResolvedType& type,
    std::unordered_set<std::string>& visiting,
    std::unordered_map<std::string, bool>& memo, int& taints) {
    // Category is deliberately not consulted: carrier
    // adaptation stamps category View on a whole
    // `ref mut T` type, so a pointee peeled of its view
    // kind still carries View even when `T` is plain data.
    // Borrowed storage is recognised structurally instead:
    // a view kind or scope here, `Str`/`Span`/`Fn` and
    // view shapes answering false below, and any borrowed
    // part answering false recursively.
    if (!type.viewKind.empty() ||
        !type.scopeName.empty() || !type.viewScope.empty() ||
        type.isGeneric || type.isUnknown() ||
        type.isOpaqueExternal()) {
        return false;
    }
    // Plain scalars and plain handles: an Id[T] copies the
    // handle, never the payload, and ArenaError is a plain
    // tag, so neither borrows its parameter.
    if (isNumericTypeName(type.name) || type.name == "Bool" ||
        type.name == "Unit" || type.name == "ArenaError" ||
        type.name == "CStrError" ||
        type.name == "Id") {
        return true;
    }
    if (type.name == "Array") {
        return type.params.size() == 2 &&
            isPlainCopyTypeInner(sema, type.params.front(), visiting, memo, taints);
    }
    if (type.name == "Tuple" || type.name == "Maybe" ||
        type.name == "Result" || type.name == "Range") {
        return std::all_of(
            type.params.begin(), type.params.end(),
            [&](const ResolvedType& param) {
                return isPlainCopyTypeInner(sema, param, visiting, memo, taints);
            });
    }
    const std::string key = type.describeQualified();
    // Memoized per top-level query: a two-field generic
    // (`Pair[T] { a: T, b: T }` nested) reaches the same
    // subterm through both fields, and re-walking it per
    // field cost 2^depth. A result that depended on the
    // cycle/budget guard below is tainted and never memoized,
    // because the same type under a shallower stack could
    // answer differently.
    if (const auto found = memo.find(key); found != memo.end()) {
        return found->second;
    }
    const int taintsBefore = taints;
    // An expanding generic instantiation (`S[Vec[T]]` inside
    // `S[T]`) mints a new key per level; layout validation
    // names that cycle, and this walk stays bounded instead
    // of recursing on it first.
    if (visiting.size() >= 128 ||
        !visiting.insert(key).second) {
        ++taints;
        return false;
    }
    bool plain = false;
    if (const ShapeInfo* shape = sema.lookupShapeForType(type);
        shape && !shape->isViewShape) {
        // A `Drop` shape is never plain-copy, however plain
        // its fields: copying it out of a borrow would create
        // a second owner whose drop runs twice.
        if (sema.typeImplementsContract(type, "Drop", {})) {
            visiting.erase(key);
            if (taints == taintsBefore) {
                memo[key] = false;
            }
            return false;
        }
        const auto bindings =
            buildTypeBindings(shape->typeParams, type.params);
        plain = std::all_of(
            shape->fieldOrder.begin(), shape->fieldOrder.end(),
            [&](const std::string& field) {
                const auto it = shape->fields.find(field);
                return it != shape->fields.end() &&
                    isPlainCopyTypeInner(
                        sema, substituteType(it->second, bindings),
                        visiting, memo, taints);
            });
    } else if (const ChoiceInfo* choice =
                   sema.lookupChoiceForType(type)) {
        const auto bindings =
            buildTypeBindings(choice->typeParams, type.params);
        plain = true;
        for (const std::string& variant : choice->variantOrder) {
            const auto it = choice->variants.find(variant);
            if (it == choice->variants.end()) {
                plain = false;
                break;
            }
            for (const ResolvedType& payload : it->second.payloadTypes) {
                if (!isPlainCopyTypeInner(
                        sema, substituteType(payload, bindings),
                        visiting, memo, taints)) {
                    plain = false;
                    break;
                }
            }
            if (!plain) {
                break;
            }
        }
    }
    visiting.erase(key);
    if (taints == taintsBefore) {
        memo[key] = plain;
    }
    return plain;
}

} // namespace

bool SemanticAnalyzer::isPlainCopyType(const ResolvedType& type) const {
    std::unordered_set<std::string> visiting;
    std::unordered_map<std::string, bool> memo;
    int taints = 0;
    return isPlainCopyTypeInner(*this, type, visiting, memo, taints);
}

bool SemanticAnalyzer::canCopyOutPlain(
    const ResolvedType& from, const ResolvedType& to) const {
    if ((from.viewKind != "ref" && from.viewKind != "ref mut") ||
        !from.viewScope.empty() || !to.viewKind.empty() ||
        to.isView() || !to.scopeName.empty() ||
        !to.viewScope.empty()) {
        return false;
    }
    ResolvedType peeled = from;
    peeled.viewKind.clear();
    peeled.viewScope.clear();
    peeled.scopeName.clear();
    return sameType(peeled, to) && isPlainCopyType(to);
}

std::optional<ResolvedType> SemanticAnalyzer::refMutPointeeType(
    const ResolvedType& target) const {
    if (target.viewKind != "ref mut") {
        return std::nullopt;
    }
    ResolvedType pointee = target;
    pointee.viewKind.clear();
    pointee.viewScope.clear();
    if (!pointee.scopeName.empty() || pointee.name == "Str" ||
        pointee.name == "Span") {
        return std::nullopt;
    }
    if (const ShapeInfo* shape = lookupShapeForType(pointee);
        shape && shape->isViewShape) {
        return std::nullopt;
    }
    // A borrowed part (`Maybe[ref T]`, `Box[Str]`, a scoped
    // view payload) keeps its own view kind/category in the
    // parameter list, unlike the carrier adaptation stamped
    // on the whole type.
    if (pointee.name != "Fn" && pointee.name != "Id" &&
        std::any_of(
            pointee.params.begin(), pointee.params.end(),
            [](const ResolvedType& param) {
                return typeCarriesBorrow(param);
            })) {
        return std::nullopt;
    }
    if (!pointee.isUnknown() && !pointee.isOpaqueExternal()) {
        pointee.category = isPlainCopyType(pointee)
            ? TypeCategory::Plain
            : TypeCategory::Owned;
    }
    return pointee;
}

bool SemanticAnalyzer::isRefMutWriteThrough(
    const ResolvedType& target, const ResolvedType& value,
    bool explicitMutableBorrow) const {
    if (explicitMutableBorrow) {
        return false;
    }
    const auto pointee = refMutPointeeType(target);
    if (!pointee) {
        return false;
    }
    return canAssignType(value, *pointee) ||
        canCopyOutPlain(value, *pointee);
}

std::optional<ResolvedType> SemanticAnalyzer::declaredFieldType(
    const ResolvedType& objectType, const std::string& field) const {
    ResolvedType base = objectType;
    base.viewKind.clear();
    base.viewScope.clear();
    if (base.name == "Tuple") {
        const auto index = parseTupleProjectionIndex(field);
        if (index.has_value() && *index < base.params.size()) {
            return base.params[*index];
        }
        return std::nullopt;
    }
    const ShapeInfo* shape = lookupShapeForType(base);
    if (!shape) {
        return std::nullopt;
    }
    const auto it = shape->fields.find(field);
    if (it == shape->fields.end()) {
        return std::nullopt;
    }
    ResolvedType fieldType = substituteType(
        it->second, buildTypeBindings(shape->typeParams, base.params));
    if (shape->isViewShape) {
        fieldType = bindFormalScopeName(
            fieldType, shape->scopeParamName, base.scopeName);
    }
    return fieldType;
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

    if (canAssignType(from, to) || canCopyOutPlain(from, to)) {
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
    std::optional<ViewSourceExpr> viewSources,
    BindingStmt* bindingDecl,
    std::string* backendBindingKeyOut,
    BindingOrigin origin) {
    auto sym = std::make_shared<Symbol>();
    sym->origin = origin;
    sym->name = name;
    sym->kind = SymbolKind::Variable;
    sym->isMutable = isMutable;
    sym->type = type;
    sym->bindingDecl = bindingDecl;
    sym->viewSources = std::move(viewSources);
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
        reportError(duplicateSpan,
                    duplicateMessage +
                        ". Hint: rename one of them; two bindings "
                        "with the same name cannot share one scope, "
                        "and the first binding stays in effect.",
                    "CAT0105");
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
