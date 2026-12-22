#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>

// Last-use borrow release: the borrow specification is dataflow
// (PRD section 22 point 5, Span; the same rule for every borrow
// carrier), so a borrow ends at the carrier binding's last use,
// not at the end of its lexical scope. The MIR borrow gate
// already proves the liveness-level property over the CFG; this
// pass stops the AST checker from rejecting the programs that
// property accepts (owner mutated after the view's last use,
// `data.push(...)` after a Span's last read, a view used only in
// one branch while the owner changes in the other).
//
// A plain rebind of the carrier (`view = data.span()`) kills the
// previous borrow: uses after the rebind read the new view, so
// they must not keep the old borrow alive across an owner
// mutation that happens before the rebind
// (`println(view[0]); data.push(4); view = data.span();
// println(view[3])`). The walker therefore records, per name,
// the sequence of uses and carrier-rebind kills. A borrow is
// also dead before a statement when the carrier's next event
// after that statement is a kill of the exact same binding in
// the exact same conditional/repeating context, with no use in
// between (a use in the rebind's own right-hand side is
// recorded before the kill, so `view = view` after a push still
// conflicts). Writing through a `ref mut` scalar carrier
// (`cell = 5`) is a use, never a kill, exactly as in
// ownership_statements.cpp.
//
// The analysis is deliberately conservative, statement-granular,
// and name-based for uses:
//   - a carrier mentioned inside any closure body never releases
//     early (the closure may run after any later statement);
//   - a carrier defined outside the current loop/scan body never
//     releases inside it (the next iteration uses it again);
//   - a token shared with another live binding (pick/try carrier
//     inheritance) never releases early;
//   - shadowing a name only extends the recorded last use, and
//     a shadowed same-name rebind never kills the outer carrier
//     (the kill must match the binding key);
//   - a conditional rebind (inside a branch, pick/try arm, or
//     loop/scan body the conflicting statement is not itself
//     in) never kills for release purposes: the path that skips
//     it still reads the old view after the join;
//   - branch joins union active borrows, so releasing on the
//     path where the carrier is dead cannot hide the borrow on
//     a path where it is still used after the join.
// What it does not do yet: release inside one statement, release
// a carrier whose last use textually follows the conflicting
// statement on a disjoint branch (the swapped-branch shape),
// release through a rebind that only happens on some paths
// (both-branch rebind included), or release through a merge
// that already dropped the carrier's lexical token. Those stay
// lexical rejects, never unsound.

namespace claw::frontend {

namespace {

bool spanBefore(const SourceSpan& left, const SourceSpan& right) {
    if (left.line != right.line) {
        return left.line < right.line;
    }
    return left.column < right.column;
}

struct LastUseWalker {
    std::unordered_map<std::string, SourceSpan>& lastUseByName;
    std::unordered_set<std::string>& closureMentionedNames;
    std::unordered_map<std::string, std::vector<CarrierLivenessEvent>>& eventsByName;
    std::unordered_map<const Stmt*, size_t>& stmtSequence;
    std::unordered_map<const Stmt*, std::vector<const void*>>& stmtContext;
    const SemanticAnalyzer* semantic = nullptr;
    bool inClosure = false;
    size_t nextSequence = 0;
    // Enclosing conditional/repeating bodies, outermost first.
    // Plain blocks, `scope`, and `raw` are transparent: they
    // always execute in sequence, so a kill inside one still
    // dominates the uses after it (the binding key, not the
    // context, is what stops a shadowed rebind from counting).
    std::vector<const void*> context;

    template <typename Body>
    void inContext(const void* id, Body&& body) {
        context.push_back(id);
        body();
        context.pop_back();
    }

    void noteUse(const IdentExpr* ident) {
        if (inClosure) {
            closureMentionedNames.insert(ident->name);
        }
        const auto existing = lastUseByName.find(ident->name);
        if (existing == lastUseByName.end() ||
            spanBefore(existing->second, ident->span)) {
            lastUseByName[ident->name] = ident->span;
        }
        eventsByName[ident->name].push_back(CarrierLivenessEvent{
            nextSequence++, false, ident->backendBindingKey, context});
    }

    void noteKill(const IdentExpr* ident) {
        eventsByName[ident->name].push_back(CarrierLivenessEvent{
            nextSequence++, true, ident->backendBindingKey, context});
    }

    // A plain `=` rebind of a borrow carrier kills its previous
    // borrow. Compound assignment and writing through a
    // `ref mut` scalar carrier read the carrier instead; both
    // stay uses. This mirrors the writeThroughCarrier
    // predicate in ownership_statements.cpp.
    bool isCarrierRebind(const AssignStmt* assign) const {
        if (assign->op != "=" || !semantic) {
            return false;
        }
        const auto* ident = dynamic_cast<const IdentExpr*>(assign->target.get());
        if (!ident || ident->backendBindingKey.empty()) {
            return false;
        }
        const ResolvedType* targetType = semantic->lookupExprType(assign->target.get());
        if (!targetType || !ownership_detail::isBorrowCarrierType(*targetType)) {
            return false;
        }
        const ResolvedType* valueType =
            assign->value ? semantic->lookupExprType(assign->value.get()) : nullptr;
        const bool writeThroughRefMutScalar =
            targetType->viewKind == "ref mut" &&
            (!valueType || !valueType->isView()) &&
            (isNumericTypeName(targetType->name) ||
             targetType->name == "Bool" || targetType->name == "Char");
        return !writeThroughRefMutScalar;
    }

    void expr(const Expr* node) {
        if (!node) {
            return;
        }
        if (const auto* ident = dynamic_cast<const IdentExpr*>(node)) {
            noteUse(ident);
        } else if (const auto* tuple = dynamic_cast<const TupleExpr*>(node)) {
            for (const auto& element : tuple->elements) expr(element.get());
        } else if (const auto* array = dynamic_cast<const ArrayExpr*>(node)) {
            for (const auto& element : array->elements) expr(element.get());
        } else if (const auto* binary = dynamic_cast<const BinaryExpr*>(node)) {
            expr(binary->left.get());
            expr(binary->right.get());
        } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(node)) {
            expr(unary->operand.get());
        } else if (const auto* call = dynamic_cast<const CallExpr*>(node)) {
            expr(call->callee.get());
            for (const auto& arg : call->args) expr(arg.get());
        } else if (const auto* member = dynamic_cast<const MemberExpr*>(node)) {
            expr(member->object.get());
        } else if (const auto* index = dynamic_cast<const IndexExpr*>(node)) {
            expr(index->object.get());
            expr(index->index.get());
        } else if (const auto* borrow = dynamic_cast<const BorrowExpr*>(node)) {
            expr(borrow->target.get());
        } else if (const auto* closure = dynamic_cast<const ClosureExpr*>(node)) {
            // Sema's capture list is authoritative; the body walk
            // also marks every mentioned name, captured or not.
            for (const ClosureCapture& capture : closure->captures) {
                closureMentionedNames.insert(capture.name);
            }
            const bool outer = inClosure;
            inClosure = true;
            inContext(closure, [&] {
                expr(closure->bodyExpr.get());
                block(closure->bodyBlock.get());
            });
            inClosure = outer;
        } else if (const auto* fstring = dynamic_cast<const FStringExpr*>(node)) {
            for (const FStringPart& part : fstring->parts) expr(part.expr.get());
        } else if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(node)) {
            for (const ShapeInitField& field : shape->fields) expr(field.value.get());
        } else if (const auto* ifExpr = dynamic_cast<const IfExpr*>(node)) {
            expr(ifExpr->condition.get());
            inContext(ifExpr->thenBlock.get(), [&] { block(ifExpr->thenBlock.get()); });
            inContext(ifExpr->elseBlock.get(), [&] { block(ifExpr->elseBlock.get()); });
        } else if (const auto* pick = dynamic_cast<const PickExpr*>(node)) {
            expr(pick->value.get());
            for (const PickBranch& branch : pick->branches) {
                inContext(branch.body.get(), [&] { block(branch.body.get()); });
            }
        }
        // Literals carry no identifier use. Every other Expr
        // subclass above is enumerated; a new subclass must be
        // added here or its uses would be invisible to release.
    }

    void block(const BlockStmt* node) {
        if (!node) {
            return;
        }
        for (const auto& statement : node->statements) {
            stmt(statement.get());
        }
    }

    void stmt(const Stmt* node) {
        if (!node) {
            return;
        }
        stmtSequence[node] = nextSequence++;
        stmtContext[node] = context;
        if (const auto* blockStmt = dynamic_cast<const BlockStmt*>(node)) {
            block(blockStmt);
        } else if (const auto* exprStmt = dynamic_cast<const ExprStmt*>(node)) {
            expr(exprStmt->expr.get());
        } else if (const auto* returnStmt = dynamic_cast<const ReturnStmt*>(node)) {
            expr(returnStmt->value.get());
        } else if (const auto* assign = dynamic_cast<const AssignStmt*>(node)) {
            if (isCarrierRebind(assign)) {
                // The right-hand side is evaluated before the
                // rebind kills the old borrow, so its uses are
                // recorded first: `view = view` reads the old
                // view and must keep it live until the kill.
                expr(assign->value.get());
                noteKill(dynamic_cast<const IdentExpr*>(assign->target.get()));
            } else {
                // The target is a use too: writing through a
                // carrier (`cell = 5`) reads the carrier binding.
                expr(assign->target.get());
                expr(assign->value.get());
            }
        } else if (const auto* binding = dynamic_cast<const BindingStmt*>(node)) {
            expr(binding->value.get());
        } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(node)) {
            expr(tryStmt->expr.get());
            inContext(tryStmt->failBlock.get(), [&] { block(tryStmt->failBlock.get()); });
        } else if (const auto* ifStmt = dynamic_cast<const IfStmt*>(node)) {
            expr(ifStmt->condition.get());
            inContext(ifStmt->thenBlock.get(), [&] { block(ifStmt->thenBlock.get()); });
            inContext(ifStmt->elseBlock.get(), [&] { block(ifStmt->elseBlock.get()); });
        } else if (const auto* loop = dynamic_cast<const LoopStmt*>(node)) {
            expr(loop->condition.get());
            inContext(loop->body.get(), [&] { block(loop->body.get()); });
        } else if (const auto* scan = dynamic_cast<const ScanStmt*>(node)) {
            expr(scan->iterable.get());
            inContext(scan->body.get(), [&] { block(scan->body.get()); });
        } else if (const auto* scoped = dynamic_cast<const ScopeStmt*>(node)) {
            block(scoped->body.get());
        } else if (const auto* pick = dynamic_cast<const PickStmt*>(node)) {
            expr(pick->value.get());
            for (const PickBranch& branch : pick->branches) {
                inContext(branch.body.get(), [&] { block(branch.body.get()); });
            }
        } else if (const auto* raw = dynamic_cast<const RawStmt*>(node)) {
            block(raw->body.get());
        }
        // Stop/skip carry no expression.
    }
};

} // namespace

void OwnershipChecker::collectLastUses(const BlockStmt* body) {
    lastUseByName.clear();
    closureMentionedNames.clear();
    carrierEventsByName.clear();
    stmtSequence.clear();
    stmtContext.clear();
    LastUseWalker walker{lastUseByName, closureMentionedNames,
                         carrierEventsByName, stmtSequence, stmtContext,
                         semantic};
    walker.block(body);
}

void OwnershipChecker::releaseDeadLexicalBorrows(const Stmt* stmt) {
    if (!stmt || !stmt->span.isValid()) {
        return;
    }
    // Tokens shared with another live binding (a pick branch
    // binding or a try binding inheriting the carrier's token)
    // stay until scope end: releasing through one name would
    // unprotect the other.
    std::unordered_map<size_t, size_t> tokenHolders;
    for (const auto& [name, state] : varStates) {
        if (state.lexicalBorrow.has_value() &&
            state.lexicalBorrow->borrowId != 0) {
            ++tokenHolders[state.lexicalBorrow->borrowId];
        }
    }

    const auto stmtSeq = stmtSequence.find(stmt);
    const auto stmtCtx = stmtContext.find(stmt);

    std::vector<std::string> dead;
    for (const auto& [name, state] : varStates) {
        if (!state.lexicalBorrow.has_value() || state.isClosureCapture) {
            continue;
        }
        if (closureMentionedNames.count(name)) {
            continue;
        }
        if (state.definedLoopDepth < loopDepth) {
            continue;
        }
        const size_t borrowId = state.lexicalBorrow->borrowId;
        if (borrowId != 0 && tokenHolders[borrowId] > 1) {
            continue;
        }
        const auto lastUse = lastUseByName.find(name);
        if (lastUse == lastUseByName.end() ||
            spanBefore(lastUse->second, stmt->span)) {
            dead.push_back(name);
            continue;
        }
        // Kill-aware release: the carrier's next event after
        // this statement is a rebind of the exact same binding
        // in the exact same context, so every later use reads
        // the new borrow and no use of the old one remains.
        if (stmtSeq == stmtSequence.end() || stmtCtx == stmtContext.end() ||
            state.backendBindingKey.empty()) {
            continue;
        }
        const auto events = carrierEventsByName.find(name);
        if (events == carrierEventsByName.end()) {
            continue;
        }
        const auto next = std::find_if(
            events->second.begin(), events->second.end(),
            [&](const CarrierLivenessEvent& event) {
                return event.sequence > stmtSeq->second;
            });
        if (next != events->second.end() && next->isKill &&
            next->bindingKey == state.backendBindingKey &&
            next->context == stmtCtx->second) {
            dead.push_back(name);
        }
    }

    for (const std::string& name : dead) {
        const auto it = varStates.find(name);
        if (it == varStates.end() || !it->second.lexicalBorrow.has_value()) {
            continue;
        }
        const BorrowToken token = *it->second.lexicalBorrow;
        it->second.lexicalBorrow.reset();
        // Release by exact borrow id when there is one: two
        // shared borrows of one owner hold equal tokens, and
        // equality release could drop the wrong carrier's token.
        const auto rootIt = varStates.find(token.rootName);
        if (rootIt == varStates.end() ||
            rootIt->second.bindingIdentity != token.rootBindingIdentity) {
            continue;
        }
        auto& borrows = rootIt->second.activeBorrows;
        const auto match = token.borrowId != 0
            ? std::find_if(borrows.rbegin(), borrows.rend(),
                           [&](const BorrowToken& active) {
                               return active.borrowId == token.borrowId;
                           })
            : std::find(borrows.rbegin(), borrows.rend(), token);
        if (match != borrows.rend()) {
            borrows.erase(std::prev(match.base()));
        }
    }
}

} // namespace claw::frontend
