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

std::optional<ViewSourceExpr> SemanticAnalyzer::resolveViewSources(
    const Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }

    if (dynamic_cast<const StringExpr*>(expr)) {
        return ViewSourceExpr{}; // static text borrows no owner
    }

    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        // `None` carries no borrow payload: like a string
        // literal it borrows no owner, so a function returning
        // `None` on one path and `Some(view)` on another has
        // exactly the view's sources.
        if (ident->name == "None") {
            const auto ctor = analysisResult.choiceConstructors.find(expr);
            if (ctor != analysisResult.choiceConstructors.end() &&
                typeCarriesBorrow(ctor->second.resultType)) {
                return ViewSourceExpr{};
            }
        }
        const auto sym = lookupSymbol(ident->name);
        if (sym && sym->kind == SymbolKind::Variable) {
            if (sym->isStatic) {
                return ViewSourceExpr{};
            }
            return sym->viewSources;
        }
        return std::nullopt;
    }

    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return resolveViewSources(member->object.get());
    }

    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return resolveViewSources(index->object.get());
    }

    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return resolveViewSources(borrow->target.get());
    }

    // A view-shape literal carries the union of its fields'
    // sources: `PairView { first: a, second: b }` may borrow
    // both owners, and the return may-set must name both so
    // callers guard each one (scoped workspace regression).
    if (auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        ViewSourceExpr joined;
        for (const auto& field : shape->fields) {
            const auto source = resolveViewSources(field.value.get());
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        ViewSourceExpr joined;
        for (const auto& element : tuple->elements) {
            const auto source = resolveViewSources(element.get());
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }

    const auto branchTail = [](const BlockStmt* block) -> const Expr* {
        if (!block || block->statements.empty()) return nullptr;
        const auto* stmt =
            dynamic_cast<const ExprStmt*>(block->statements.back().get());
        return stmt ? stmt->expr.get() : nullptr;
    };

    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        const auto a = resolveViewSources(branchTail(ifExpr->thenBlock.get()));
        const auto b = resolveViewSources(branchTail(ifExpr->elseBlock.get()));
        if (!a.has_value() || !b.has_value()) return std::nullopt;
        return unionViewSources(*a, *b);
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        if (pickExpr->branches.empty()) return std::nullopt;
        ViewSourceExpr joined;
        for (const auto& branch : pickExpr->branches) {
            const auto source =
                resolveViewSources(branchTail(branch.body.get()));
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // Carrier constructors pass the payload's sources
        // through: `Some(self.values.span())` borrows exactly
        // what the span borrows, and `Fail(...)` carries only
        // the owned error, so it borrows no owner. Only the
        // builtin Maybe/Result carriers unwrap; a user choice
        // may not store a borrowed payload at all.
        const auto ctor = analysisResult.choiceConstructors.find(expr);
        if (ctor != analysisResult.choiceConstructors.end() &&
            typeCarriesBorrow(ctor->second.resultType)) {
            if ((ctor->second.variantName == "Some" ||
                 ctor->second.variantName == "Ok") &&
                call->args.size() == 1) {
                return resolveViewSources(call->args.front().get());
            }
            if (ctor->second.variantName == "Fail" ||
                ctor->second.variantName == "None") {
                return ViewSourceExpr{};
            }
            return std::nullopt;
        }

        const FunctionSignature* signature = nullptr;
        std::optional<MethodSignature> methodSignature;
        const Expr* receiverExpr = nullptr;

        if (auto* calleeIdent = dynamic_cast<const IdentExpr*>(call->callee.get())) {
            signature = lookupFunctionSignature(calleeIdent->name);
        } else if (auto* member = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            receiverExpr = member->object.get();
            if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
                const auto sym = lookupSymbol(objectIdent->name);
                if (sym && sym->kind == SymbolKind::Module && sym->moduleInfo) {
                    const auto exported = sym->moduleInfo->exportedItems.find(member->member);
                    if (exported != sym->moduleInfo->exportedItems.end() &&
                        exported->second.kind == SymbolKind::Function &&
                        exported->second.functionSignature.has_value()) {
                        signature = &*exported->second.functionSignature;
                        receiverExpr = nullptr; // qualified fn, no receiver
                    }
                }
            }
            if (!signature) {
                methodSignature = lookupMethodSignature(call->callee.get());
            }
        }

        if (methodSignature.has_value()) {
            if (methodSignature->viewReturnFromReceiver) {
                return resolveViewSources(receiverExpr);
            }
            if (methodSignature->viewReturnSourceArg.has_value()) {
                const size_t sourceIndex =
                    *methodSignature->viewReturnSourceArg;
                if (sourceIndex < call->args.size()) {
                    return resolveViewSources(
                        call->args[sourceIndex].get());
                }
                return std::nullopt;
            }
            signature = &methodSignature->function;
        }

        if (!signature || signature->externalInfo.has_value() ||
            !typeCarriesBorrow(signature->returnType)) {
            // A closure call (captures unknown here), a
            // foreign result, or a non-carrier return: no
            // proven source expression.
            return std::nullopt;
        }
        if (!signature->hasViewReturnSourceSummary() &&
            !signature->scopeReturnSourceParam.has_value()) {
            return std::nullopt;
        }

        // One input expression per callee parameter index:
        // a method's receiver is index 0 and explicit
        // argument k - 1 is index k; a free function's
        // argument k is index k. An input whose own
        // provenance is unknown is recorded unknown and only
        // poisons the result if the callee summary selects
        // it, so forwarding `inner(ref a, local)` stays exact
        // when `inner` never returns its second input.
        ViewSourceExpr::CallTerm term;
        const bool isMethod = methodSignature.has_value();
        if (isMethod) {
            const auto receiver = resolveViewSources(receiverExpr);
            ViewSourceExpr unknown;
            unknown.unknown = true;
            term.inputs.push_back(receiver.value_or(unknown));
        }
        for (const auto& arg : call->args) {
            const auto input = resolveViewSources(arg.get());
            ViewSourceExpr unknown;
            unknown.unknown = true;
            term.inputs.push_back(input.value_or(unknown));
        }

        // A local declaration's summary is its return
        // equation, evaluated to a fixpoint after every body
        // is analyzed; anything else (a contract method
        // through a bound, an imported `share` fn/method)
        // carries its complete may-set in the signature --
        // proven exact for an export, every borrow-typed
        // input for a contract -- and is fixed here.
        const std::string localPrefix = currentModuleName + "::";
        const bool isLocal =
            !signature->identity.empty() &&
            signature->identity.starts_with(localPrefix) &&
            analysisResult.functionsByName.end() !=
                std::find_if(
                    analysisResult.functionsByName.begin(),
                    analysisResult.functionsByName.end(),
                    [&](const auto& entry) {
                        return entry.second.identity ==
                            signature->identity;
                    });
        ViewSourceExpr result;
        if (isLocal) {
            term.calleeIdentity = signature->identity;
        } else {
            term.hasFixedSources = true;
            if (signature->hasViewReturnSourceSummary()) {
                const auto sources = signature->viewReturnSources();
                term.fixedSources.assign(sources.begin(), sources.end());
            } else if (signature->scopeReturnSourceParam.has_value() &&
                       *signature->scopeReturnSourceParam != SIZE_MAX) {
                // Scoped-view return with no carrier summary:
                // the one parameter sharing the scope name
                // (a method's scope index counts explicit
                // arguments, hence the receiver offset).
                term.fixedSources.push_back(
                    *signature->scopeReturnSourceParam +
                    (isMethod ? 1 : 0));
            }
        }
        result.calls.push_back(std::move(term));
        return result;
    }

    return std::nullopt;
}

void SemanticAnalyzer::recordViewReturnSources(const Expr* value,
                                               const AstNode* node) {
    if (!currentViewReturnNode) {
        currentViewReturnNode = node;
    }
    const auto sources = value ? resolveViewSources(value) : std::nullopt;
    if (!sources.has_value()) {
        reportError(
            node,
            "Returned ref value must come from one of the function's ref parameters. Hint: return a view derived from a ref parameter, or return an owned `String` copy (`view.to_string()`) instead.",
            "CAT0114");
        currentViewReturnSources.unknown = true;
        currentViewReturnSeen = true;
        return;
    }
    currentViewReturnSources =
        unionViewSources(std::move(currentViewReturnSources), *sources);
    currentViewReturnSeen = true;
}

void SemanticAnalyzer::refineViewReturnSummaries() {
    if (viewReturnEquations.empty()) {
        return;
    }
    // Least fixpoint over the local equations, starting
    // from the empty set: a recursive return contributes
    // only what some base path returns, so a parameter no
    // return can reach stays out of the may-set (mutating
    // its owner at a call site stays legal). Sets only
    // grow and each is bounded by the parameter count, so
    // iteration terminates; the guard bound is a backstop,
    // and an equation that does not stabilize keeps its
    // conservative summary instead of claiming exactness.
    std::unordered_map<std::string, std::set<size_t>> summaries;
    for (const auto& [identity, equation] : viewReturnEquations) {
        (void)equation;
        summaries[identity] = {};
    }
    bool stable = false;
    for (int iteration = 0; iteration < 256 && !stable; ++iteration) {
        stable = true;
        for (const auto& [identity, equation] : viewReturnEquations) {
            if (!equation.seen || equation.sources.unknown) {
                continue;
            }
            const auto evaluated =
                evaluateViewSources(equation.sources, summaries);
            if (!evaluated.has_value()) {
                continue;
            }
            if (*evaluated != summaries[identity]) {
                summaries[identity] = *evaluated;
                stable = false;
            }
        }
    }
    if (!stable) {
        return;
    }
    for (const auto& [identity, equation] : viewReturnEquations) {
        if (!equation.seen || equation.sources.unknown) {
            continue;
        }
        const auto evaluated =
            evaluateViewSources(equation.sources, summaries);
        if (!evaluated.has_value()) {
            // A selected call input is unproven: the returned
            // carrier may borrow a local owner forwarded
            // through the callee, which escapes here. (A
            // directly unknown return already reported at
            // record time and sets sources.unknown.)
            reportError(
                equation.node,
                "Returned ref value must come from one of the function's ref parameters. Hint: return a view derived from a ref parameter, or return an owned `String` copy (`view.to_string()`) instead.",
                "CAT0114");
            continue;
        }
        for (auto& [fn, signature] :
             analysisResult.functionSignatures) {
            (void)fn;
            if (signature.identity == identity) {
                signature.setViewReturnSources(*evaluated, true);
            }
        }
        const auto named =
            analysisResult.functionsByName.find(equation.signatureKey);
        if (named != analysisResult.functionsByName.end() &&
            named->second.identity == identity) {
            named->second.setViewReturnSources(*evaluated, true);
        }
        // Method-call signatures recorded during analysis
        // (a forward-referenced method resolved before its
        // body) carry the conservative set; ownership and
        // MIR read those copies, so refine them too.
        for (auto& [callee, method] :
             analysisResult.callMethodSignatures) {
            (void)callee;
            if (method.function.identity == identity) {
                method.function.setViewReturnSources(*evaluated, true);
            }
        }
    }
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
    std::optional<ViewSourceExpr> viewSources,
    BindingStmt* bindingDecl,
    std::string* backendBindingKeyOut) {
    auto sym = std::make_shared<Symbol>();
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
