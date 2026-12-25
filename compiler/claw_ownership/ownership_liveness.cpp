#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/range_literal.h"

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
// the sequence of uses and carrier-rebind kills, every
// return/stop/skip exit, and the structured context each event
// sits in (branch of an `if`/`pick` in statement or expression
// form, loop/scan body, `try` fail block, short-circuit right
// operand, closure body; plain blocks and `scope` are
// transparent because they always execute in sequence).
//
// Release before a statement is then a structured may-live
// proof over that event stream: starting with the old borrow
// live at the statement, is there any path that reads the
// carrier again without passing a kill of the exact same
// binding first? Branch groups evaluate every branch (a
// literal `if` condition evaluates only the branch that can
// run, the same boundary definite assignment trusts; `pick`
// is exhaustive, so exactly one branch runs and a branch
// with no rebind keeps the borrow live at the join). A
// loop/scan body evaluates once with the borrow live, which
// covers every later iteration because the may-live state is
// a single bit and a later iteration can only re-enter with
// that same bit; a conditional loop or a scan that may be
// empty also keeps the borrow live past it, an unconditional
// loop leaves only through `stop`/`return`, `loop false`
// never enters, and a scan over an Array or a provably
// non-empty range literal always enters. A
// `try` fail block may run and then diverges (the terminal
// fail block sema enforces), while the success path skips
// it. A short-circuit right operand may be skipped unless a
// literal left operand forces it. Return/stop/skip exits are
// tracked until they cross the repeat they target, so a
// branch that returns or stops without rebinding does not
// keep the borrow live at the join, while a stop path that
// still holds the old view does keep it live after the loop.
// A use in a rebind's own right-hand side is recorded before
// the kill, so `view = view` after a push still conflicts,
// and writing through a `ref mut` scalar carrier (`cell = 5`)
// is a use, never a kill, exactly as in
// ownership_statements.cpp. Defining a carrier binding is a
// kill of that binding, so a loop-local carrier reborn each
// iteration does not keep the previous iteration's borrow
// alive; a shadowed same-name define or rebind has a
// different binding key and never kills the outer carrier.
//
// The analysis stays conservative, statement-granular, and
// name-based for uses:
//   - a carrier borrow-captured (or otherwise mentioned)
//     inside a closure body never releases early (the
//     closure may run after any later statement, and the
//     carrier's own token is its only guard); a move
//     capture transfers the guard to a clone token tagged
//     with the adopting closure binding, so the carrier's
//     original token releases like any dead carrier while
//     the clone guards the owner for the closure's life;
//   - a carrier defined outside the current loop/scan body
//     releases inside it only through the flow proof, which
//     evaluates the body again for the next iteration, and
//     never when its name appears in a loop condition (the
//     condition use sits before the body, where a proof
//     starting inside the body cannot see it); the textual
//     last-use shortcut stays off inside a repeating body,
//     because a use textually before the statement runs again
//     on the next iteration;
//   - a token shared with another live binding (pick/try
//     carrier inheritance) never releases early;
//   - shadowing a name only extends the recorded uses, so a
//     shadowed use after the statement blocks the release;
//   - release only removes tokens the checker still holds
//     on the current path, found by the carrier binding key
//     stamped on each token at acquisition, so a token a
//     branch/loop join carried past its carrier's lexical
//     token still releases through that carrier alone.
// Those stay lexical rejects, never unsound.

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
    std::unordered_set<std::string>& escapingUseNames;
    std::unordered_set<std::string>& loopConditionUseNames;
    std::unordered_map<std::string, std::vector<CarrierLivenessEvent>>& eventsByName;
    std::vector<CarrierExitEvent>& exits;
    std::unordered_map<const void*, CarrierContextInfo>& contexts;
    std::unordered_map<const void*, CarrierAltGroup>& altGroups;
    std::unordered_map<const Stmt*, size_t>& stmtSequence;
    std::unordered_map<const Stmt*, std::vector<const void*>>& stmtContext;
    const SemanticAnalyzer* semantic = nullptr;
    bool inClosure = false;
    // Escape classification for closure carriers: an identifier
    // use is non-escaping only in the positions expr()/stmt()
    // explicitly allow (direct call callee, a call argument the
    // callee cannot keep, a copy/call-result binding or rebind
    // whose new binding adopts the capture tokens). Every other
    // use may store, return, or capture the closure, so its
    // capture borrow stays lexical.
    bool identUseAllowed = false;
    bool callArgUseAllowed = false;
    bool inLoopCondition = false;
    // Captures of the closure bodies currently being walked,
    // innermost last: (name, isMove). A borrow capture keeps
    // the captured carrier's own token as the only guard on
    // its owner, so the carrier never releases early. A move
    // capture transfers that guard to a clone token tagged
    // with the adopting closure binding (or lexical when no
    // binding adopts it), so the carrier's original token is
    // an ordinary dead carrier once its last use passes and
    // the clone alone guards the owner while the closure is
    // live. Only borrow/unknown mentions therefore enter
    // closureMentionedNames / escapingUseNames.
    std::vector<std::pair<std::string, bool>> closureCaptures;

    bool moveCapturedHere(const std::string& name) const {
        for (auto it = closureCaptures.rbegin();
             it != closureCaptures.rend(); ++it) {
            if (it->first == name) {
                return it->second;
            }
        }
        return false;
    }
    size_t nextSequence = 0;
    // Enclosing conditional/repeating bodies, outermost first.
    std::vector<const void*> context;

    template <typename Body>
    void inContext(const void* id, CarrierContextInfo info, Body&& body) {
        info.startSequence = nextSequence;
        context.push_back(id);
        body();
        context.pop_back();
        info.endSequence = nextSequence;
        contexts[id] = info;
    }

    // One `if`/`pick` branch group: every branch is recorded,
    // including a missing `else` as a null branch that keeps
    // the borrow live, so the proof cannot mistake a
    // conditional rebind for one that happens on every path.
    template <typename Branches>
    void altGroup(const void* groupId, std::optional<bool> literal,
                  std::vector<const void*> branchIds, Branches&& branches) {
        CarrierAltGroup group;
        group.branches = std::move(branchIds);
        group.literal = literal;
        group.startSequence = nextSequence;
        altGroups[groupId] = group;
        branches();
        altGroups[groupId].endSequence = nextSequence;
    }

    void altBranch(const void* groupId, const BlockStmt* branch) {
        if (!branch) {
            return;
        }
        CarrierContextInfo info;
        info.kind = CarrierContextKind::AltBranch;
        info.group = groupId;
        inContext(branch, info, [&] { block(branch); });
    }

    void noteUse(const IdentExpr* ident) {
        const bool moveCapture = inClosure && moveCapturedHere(ident->name);
        if (inClosure && !moveCapture) {
            closureMentionedNames.insert(ident->name);
        }
        if (!identUseAllowed && !moveCapture) {
            escapingUseNames.insert(ident->name);
        }
        if (inLoopCondition) {
            loopConditionUseNames.insert(ident->name);
        }
        const auto existing = lastUseByName.find(ident->name);
        if (existing == lastUseByName.end() ||
            spanBefore(existing->second, ident->span)) {
            lastUseByName[ident->name] = ident->span;
        }
        eventsByName[ident->name].push_back(CarrierLivenessEvent{
            nextSequence++, CarrierEventKind::Use,
            ident->backendBindingKey, context});
    }

    void noteKill(const std::string& name, const std::string& bindingKey) {
        if (inClosure) {
            // A closure that rebinds the carrier captures it;
            // it may run after any later statement.
            closureMentionedNames.insert(name);
        }
        eventsByName[name].push_back(CarrierLivenessEvent{
            nextSequence++, CarrierEventKind::Kill, bindingKey, context});
    }

    void noteExit(CarrierExitKind kind) {
        if (inClosure) {
            // A closure's return is not the function's exit,
            // and the closure guard already blocks release
            // for every name it mentions.
            return;
        }
        exits.push_back(CarrierExitEvent{nextSequence++, kind, context});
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
        if (!targetType ||
            (!ownership_detail::isBorrowCarrierType(*targetType) &&
             targetType->name != "Fn")) {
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

    // Defining a carrier binding kills that binding's previous
    // borrow instance: a loop-local carrier is reborn each
    // iteration, so the next iteration's reads belong to the
    // new borrow. The binding key keeps a shadowed define
    // from killing the outer carrier.
    void noteDefine(const std::string& name, const std::string& bindingKey,
                    const ResolvedType* type) {
        if (bindingKey.empty() || !type ||
            (!ownership_detail::isBorrowCarrierType(*type) &&
             type->name != "Fn")) {
            return;
        }
        noteKill(name, bindingKey);
    }

    // Walk a binding/rebind value: a plain copy or a call whose
    // result the new binding holds adopts the closure's capture
    // tokens there, so closure uses inside it do not escape.
    // An `if`/`pick` merge is the same transfer through its
    // branch tails: adoptClosureValue clones the capture
    // tokens of every closure binding a tail mentions onto
    // the new binding (duplicateClosureCaptureTokens walks
    // the tails), so a tail copy does not escape either; the
    // condition/scrutinee and non-tail branch statements are
    // ordinary uses, and the alt-group context is recorded
    // exactly as in expr() so the flow proof still sees
    // which branch each use/kill sits in. Any other shape (a
    // container, a choice payload, a field) may store the
    // closure where no binding adopts it.
    void adoptedBlock(const BlockStmt* branch) {
        if (!branch) {
            return;
        }
        for (size_t i = 0; i < branch->statements.size(); ++i) {
            const Stmt* statement = branch->statements[i].get();
            const auto* tail =
                dynamic_cast<const ExprStmt*>(statement);
            if (i + 1 == branch->statements.size() && tail &&
                tail->expr) {
                stmtSequence[statement] = nextSequence++;
                stmtContext[statement] = context;
                adoptedValue(tail->expr.get());
            } else {
                stmt(statement);
            }
        }
    }

    void altBranchAdopted(const void* groupId,
                          const BlockStmt* branch) {
        if (!branch) {
            return;
        }
        CarrierContextInfo info;
        info.kind = CarrierContextKind::AltBranch;
        info.group = groupId;
        inContext(branch, info, [&] { adoptedBlock(branch); });
    }

    void adoptedValue(const Expr* node) {
        if (!node) {
            return;
        }
        if (dynamic_cast<const IdentExpr*>(node)) {
            const bool saved = identUseAllowed;
            identUseAllowed = true;
            expr(node);
            identUseAllowed = saved;
        } else if (dynamic_cast<const CallExpr*>(node)) {
            const bool saved = callArgUseAllowed;
            callArgUseAllowed = true;
            expr(node);
            callArgUseAllowed = saved;
        } else if (const auto* ifExpr =
                       dynamic_cast<const IfExpr*>(node)) {
            expr(ifExpr->condition.get());
            altGroup(ifExpr,
                     ownership_detail::literalBoolCondition(
                         ifExpr->condition.get()),
                     {ifExpr->thenBlock.get(),
                      ifExpr->elseBlock.get()},
                     [&] {
                         altBranchAdopted(ifExpr,
                                          ifExpr->thenBlock.get());
                         altBranchAdopted(ifExpr,
                                          ifExpr->elseBlock.get());
                     });
        } else if (const auto* pick =
                       dynamic_cast<const PickExpr*>(node)) {
            expr(pick->value.get());
            std::vector<const void*> branchIds;
            for (const PickBranch& branch : pick->branches) {
                branchIds.push_back(branch.body.get());
            }
            altGroup(pick, std::nullopt, std::move(branchIds),
                     [&] {
                         for (const PickBranch& branch :
                              pick->branches) {
                             altBranchAdopted(pick,
                                              branch.body.get());
                         }
                     });
        } else {
            expr(node);
        }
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
            if (binary->op == "and" || binary->op == "or") {
                // The right operand may never evaluate, so a
                // rebind inside it only kills on the paths
                // that reach it. A literal left operand
                // decides: `true and ...` / `false or ...`
                // always evaluate it, the opposite never.
                CarrierContextInfo info;
                info.kind = CarrierContextKind::Optional;
                const auto literal =
                    ownership_detail::literalBoolCondition(binary->left.get());
                if (literal.has_value()) {
                    const bool evaluatesRight =
                        binary->op == "and" ? *literal : !*literal;
                    info.neverEnters = !evaluatesRight;
                    info.maySkip = !evaluatesRight;
                } else {
                    info.maySkip = true;
                }
                inContext(binary->right.get(), info,
                          [&] { expr(binary->right.get()); });
            } else {
                expr(binary->right.get());
            }
        } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(node)) {
            expr(unary->operand.get());
        } else if (const auto* call = dynamic_cast<const CallExpr*>(node)) {
            // A direct call of the closure binding cannot keep
            // it. A closure passed as an argument to a plain
            // function whose result holds no closure and which
            // receives no `ref mut` it could store it through
            // (`apply(mul, 14)`) likewise ends with the call,
            // the same trust a `ref` argument gets. A method
            // argument may be stored by the receiver
            // (`fs.push(mul)`, `arena.alloc(mul)`), and a result
            // holding a closure may be the argument itself, so
            // those escape unless a binding adopts the result
            // (callArgUseAllowed, set by adoptedValue).
            if (dynamic_cast<const IdentExpr*>(call->callee.get())) {
                const bool saved = identUseAllowed;
                identUseAllowed = true;
                expr(call->callee.get());
                identUseAllowed = saved;
            } else {
                expr(call->callee.get());
            }
            const ResolvedType* resultType =
                semantic ? semantic->lookupExprType(node) : nullptr;
            bool hasRefMutArg = false;
            for (const auto& arg : call->args) {
                if (const auto* borrow =
                        dynamic_cast<const BorrowExpr*>(arg.get())) {
                    hasRefMutArg = hasRefMutArg || borrow->isMutable;
                }
            }
            const bool argCannotEscape =
                callArgUseAllowed ||
                (dynamic_cast<const IdentExpr*>(call->callee.get()) &&
                 resultType &&
                 !ownership_detail::typeContainsFn(*resultType) &&
                 !hasRefMutArg);
            for (const auto& arg : call->args) {
                if (argCannotEscape &&
                    dynamic_cast<const IdentExpr*>(arg.get())) {
                    const bool saved = identUseAllowed;
                    identUseAllowed = true;
                    expr(arg.get());
                    identUseAllowed = saved;
                } else {
                    expr(arg.get());
                }
            }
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
            // A move capture transfers the carrier guard to the
            // clone token (see closureCaptures), so only a
            // borrow capture marks the carrier closure-mentioned.
            const size_t captureDepth = closureCaptures.size();
            for (const ClosureCapture& capture : closure->captures) {
                if (!closure->isMove) {
                    closureMentionedNames.insert(capture.name);
                }
                closureCaptures.push_back({capture.name, closure->isMove});
            }
            const bool outer = inClosure;
            inClosure = true;
            CarrierContextInfo info;
            info.kind = CarrierContextKind::Closure;
            inContext(closure, info, [&] {
                expr(closure->bodyExpr.get());
                block(closure->bodyBlock.get());
            });
            inClosure = outer;
            closureCaptures.resize(captureDepth);
        } else if (const auto* fstring = dynamic_cast<const FStringExpr*>(node)) {
            for (const FStringPart& part : fstring->parts) expr(part.expr.get());
        } else if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(node)) {
            for (const ShapeInitField& field : shape->fields) expr(field.value.get());
        } else if (const auto* ifExpr = dynamic_cast<const IfExpr*>(node)) {
            expr(ifExpr->condition.get());
            altGroup(ifExpr,
                     ownership_detail::literalBoolCondition(ifExpr->condition.get()),
                     {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()},
                     [&] {
                         altBranch(ifExpr, ifExpr->thenBlock.get());
                         altBranch(ifExpr, ifExpr->elseBlock.get());
                     });
        } else if (const auto* pick = dynamic_cast<const PickExpr*>(node)) {
            expr(pick->value.get());
            std::vector<const void*> branchIds;
            for (const PickBranch& branch : pick->branches) {
                branchIds.push_back(branch.body.get());
            }
            altGroup(pick, std::nullopt, std::move(branchIds), [&] {
                for (const PickBranch& branch : pick->branches) {
                    altBranch(pick, branch.body.get());
                }
            });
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
            noteExit(CarrierExitKind::Return);
        } else if (const auto* assign = dynamic_cast<const AssignStmt*>(node)) {
            if (isCarrierRebind(assign)) {
                // The right-hand side is evaluated before the
                // rebind kills the old borrow, so its uses are
                // recorded first: `view = view` reads the old
                // view and must keep it live until the kill.
                adoptedValue(assign->value.get());
                const auto* target =
                    dynamic_cast<const IdentExpr*>(assign->target.get());
                noteKill(target->name, target->backendBindingKey);
            } else {
                // The target is a use too: writing through a
                // carrier (`cell = 5`) reads the carrier binding.
                expr(assign->target.get());
                expr(assign->value.get());
            }
        } else if (const auto* binding = dynamic_cast<const BindingStmt*>(node)) {
            adoptedValue(binding->value.get());
            if (semantic && !binding->tuplePattern) {
                const auto typeIt =
                    semantic->result().bindingTypes.find(binding);
                if (typeIt != semantic->result().bindingTypes.end()) {
                    noteDefine(binding->name, binding->backendBindingKey,
                               &typeIt->second);
                }
            }
        } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(node)) {
            expr(tryStmt->expr.get());
            if (tryStmt->failBlock) {
                CarrierContextInfo info;
                info.kind = CarrierContextKind::TryFail;
                inContext(tryStmt->failBlock.get(), info,
                          [&] { block(tryStmt->failBlock.get()); });
            }
            if (semantic) {
                const auto typeIt =
                    semantic->result().tryBindingTypes.find(tryStmt);
                if (typeIt != semantic->result().tryBindingTypes.end()) {
                    noteDefine(tryStmt->name, tryStmt->backendBindingKey,
                               &typeIt->second);
                }
            }
        } else if (const auto* ifStmt = dynamic_cast<const IfStmt*>(node)) {
            expr(ifStmt->condition.get());
            altGroup(ifStmt,
                     ownership_detail::literalBoolCondition(ifStmt->condition.get()),
                     {ifStmt->thenBlock.get(), ifStmt->elseBlock.get()},
                     [&] {
                         altBranch(ifStmt, ifStmt->thenBlock.get());
                         altBranch(ifStmt, ifStmt->elseBlock.get());
                     });
        } else if (const auto* loop = dynamic_cast<const LoopStmt*>(node)) {
            const bool savedCondition = inLoopCondition;
            inLoopCondition = true;
            expr(loop->condition.get());
            inLoopCondition = savedCondition;
            CarrierContextInfo info;
            info.kind = CarrierContextKind::Repeat;
            const auto literal = loop->condition
                ? ownership_detail::literalBoolCondition(loop->condition.get())
                : std::optional<bool>(true);
            info.neverEnters = literal.has_value() && !*literal;
            info.maySkip = !literal.has_value();
            // A conditional loop leaves at its condition; an
            // unconditional one leaves only through stop/return.
            info.fallthroughExits = !literal.has_value();
            inContext(loop->body.get(), info, [&] { block(loop->body.get()); });
        } else if (const auto* scan = dynamic_cast<const ScanStmt*>(node)) {
            expr(scan->iterable.get());
            CarrierContextInfo info;
            info.kind = CarrierContextKind::Repeat;
            const ResolvedType* iterableType =
                semantic ? semantic->lookupExprType(scan->iterable.get())
                         : nullptr;
            // A scan over an Array always has an element to
            // enter with, and so does a scan over a provably
            // non-empty range/vec/string literal; any other
            // scan may be empty. Every scan ends after its
            // last item.
            info.maySkip = (!iterableType ||
                            iterableType->name != "Array") &&
                           !scanIterableLiteralMustEnter(scan->iterable.get());
            info.fallthroughExits = true;
            inContext(scan->body.get(), info, [&] {
                if (semantic) {
                    const auto typeIt =
                        semantic->result().scanItemTypes.find(scan);
                    if (typeIt != semantic->result().scanItemTypes.end()) {
                        noteDefine(scan->itemName, scan->itemBindingKey,
                                   &typeIt->second);
                    }
                }
                block(scan->body.get());
            });
        } else if (const auto* scoped = dynamic_cast<const ScopeStmt*>(node)) {
            block(scoped->body.get());
        } else if (const auto* pick = dynamic_cast<const PickStmt*>(node)) {
            expr(pick->value.get());
            std::vector<const void*> branchIds;
            for (const PickBranch& branch : pick->branches) {
                branchIds.push_back(branch.body.get());
            }
            altGroup(pick, std::nullopt, std::move(branchIds), [&] {
                for (const PickBranch& branch : pick->branches) {
                    altBranch(pick, branch.body.get());
                }
            });
        } else if (const auto* raw = dynamic_cast<const RawStmt*>(node)) {
            block(raw->body.get());
        } else if (dynamic_cast<const StopStmt*>(node)) {
            noteExit(CarrierExitKind::Stop);
        } else if (dynamic_cast<const SkipStmt*>(node)) {
            noteExit(CarrierExitKind::Skip);
        }
    }
};

} // namespace

void OwnershipChecker::collectLastUses(const BlockStmt* body) {
    lastUseByName.clear();
    closureMentionedNames.clear();
    escapingUseNames.clear();
    loopConditionUseNames.clear();
    carrierEventsByName.clear();
    carrierExits.clear();
    carrierContexts.clear();
    carrierAltGroups.clear();
    stmtSequence.clear();
    stmtContext.clear();
    LastUseWalker walker{lastUseByName, closureMentionedNames,
                         escapingUseNames, loopConditionUseNames,
                         carrierEventsByName, carrierExits, carrierContexts,
                         carrierAltGroups, stmtSequence, stmtContext,
                         semantic};
    walker.block(body);
}

void OwnershipChecker::releaseDeadLexicalBorrows(const Stmt* stmt) {
    if (!stmt || !stmt->span.isValid()) {
        return;
    }
    // Which binding holds each lexical token id. A token
    // shared with another live binding (a pick branch binding
    // or a try binding inheriting the carrier's token) stays
    // until scope end: releasing through one name would
    // unprotect the other.
    std::unordered_map<size_t, std::vector<std::string>> tokenHolders;
    for (const auto& [name, state] : varStates) {
        if (state.lexicalBorrow.has_value() &&
            state.lexicalBorrow->borrowId != 0) {
            tokenHolders[state.lexicalBorrow->borrowId].push_back(name);
        }
    }

    const auto stmtSeq = stmtSequence.find(stmt);
    const auto stmtCtx = stmtContext.find(stmt);

    struct DeadCarrier {
        std::string name;
        std::vector<size_t> borrowIds;
        std::optional<BorrowToken> lexicalToken;
    };
    std::vector<DeadCarrier> dead;
    for (const auto& [name, state] : varStates) {
        if (state.isClosureCapture || state.backendBindingKey.empty() ||
            (!ownership_detail::isBorrowCarrierType(state.type) &&
             state.type.name != "Fn")) {
            continue;
        }
        if (closureMentionedNames.count(name)) {
            continue;
        }
        // A closure binding with an escaping use may be called
        // after any later statement through the place it escaped
        // to; its capture borrows stay lexical. (Ordinary
        // carriers already guard their aliases by token.)
        if (state.type.name == "Fn" && escapingUseNames.count(name)) {
            continue;
        }
        // A carrier defined outside this repeating body: the
        // next iteration may read it again, so only the flow
        // proof below (which re-evaluates the body for the
        // back edge) may release it here, and a loop-condition
        // use of its name blocks even that.
        const bool outerCarrierInLoop =
            state.definedLoopDepth < loopDepth;
        if (outerCarrierInLoop && loopConditionUseNames.count(name)) {
            continue;
        }
        // The carrier's active tokens: the one it still holds
        // lexically, plus every token it acquired that a
        // branch/loop join carried past the point where the
        // lexical token was merged away or replaced by another
        // path's token. The carrier binding key on the token
        // keeps an alias carrier's equal token out of this set.
        std::vector<size_t> borrowIds;
        const auto addBorrowId = [&](size_t borrowId) {
            if (borrowId != 0 &&
                std::find(borrowIds.begin(), borrowIds.end(), borrowId) ==
                    borrowIds.end()) {
                borrowIds.push_back(borrowId);
            }
        };
        if (state.lexicalBorrow.has_value()) {
            addBorrowId(state.lexicalBorrow->borrowId);
        }
        for (const auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            for (const BorrowToken& active : ownerState.activeBorrows) {
                if (active.carrierBindingKey == state.backendBindingKey) {
                    addBorrowId(active.borrowId);
                }
            }
        }
        if (borrowIds.empty() && !state.lexicalBorrow.has_value()) {
            continue;
        }
        bool sharedWithOther = false;
        for (const size_t borrowId : borrowIds) {
            const auto holders = tokenHolders.find(borrowId);
            if (holders == tokenHolders.end()) {
                continue;
            }
            for (const std::string& holder : holders->second) {
                if (holder != name) {
                    sharedWithOther = true;
                }
            }
        }
        if (sharedWithOther) {
            continue;
        }
        const auto lastUse = lastUseByName.find(name);
        if (!outerCarrierInLoop &&
            (lastUse == lastUseByName.end() ||
             spanBefore(lastUse->second, stmt->span))) {
            dead.push_back(DeadCarrier{name, borrowIds, state.lexicalBorrow});
            continue;
        }
        // Flow-aware release: no path from this statement
        // reads the carrier before a kill of the exact same
        // binding, so every later use reads a new borrow (or
        // the carrier is dead on that path).
        if (stmtSeq == stmtSequence.end() || stmtCtx == stmtContext.end()) {
            continue;
        }
        const auto events = carrierEventsByName.find(name);
        if (events == carrierEventsByName.end()) {
            continue;
        }
        if (ownership_detail::carrierNoUseBeforeKill(
                events->second, carrierExits, carrierContexts,
                carrierAltGroups, state.backendBindingKey, stmtSeq->second,
                stmtCtx->second)) {
            dead.push_back(DeadCarrier{name, borrowIds, state.lexicalBorrow});
        }
    }

    for (const DeadCarrier& carrier : dead) {
        const auto it = varStates.find(carrier.name);
        if (it != varStates.end() && it->second.lexicalBorrow.has_value() &&
            carrier.lexicalToken.has_value() &&
            it->second.lexicalBorrow->borrowId ==
                carrier.lexicalToken->borrowId) {
            it->second.lexicalBorrow.reset();
        }
        // Release by exact borrow id: two shared borrows of one
        // owner hold equal tokens, and equality release could
        // drop the wrong carrier's token.
        for (auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            auto& borrows = ownerState.activeBorrows;
            borrows.erase(
                std::remove_if(borrows.begin(), borrows.end(),
                               [&](const BorrowToken& active) {
                                   return std::find(carrier.borrowIds.begin(),
                                                    carrier.borrowIds.end(),
                                                    active.borrowId) !=
                                          carrier.borrowIds.end();
                               }),
                borrows.end());
        }
        // A lexical token without an id (transient acquisition)
        // releases by equality on its root, as before.
        if (carrier.lexicalToken.has_value() &&
            carrier.lexicalToken->borrowId == 0) {
            const BorrowToken& token = *carrier.lexicalToken;
            const auto rootIt = varStates.find(token.rootName);
            if (rootIt != varStates.end() &&
                rootIt->second.bindingIdentity == token.rootBindingIdentity) {
                auto& borrows = rootIt->second.activeBorrows;
                const auto match =
                    std::find(borrows.rbegin(), borrows.rend(), token);
                if (match != borrows.rend()) {
                    borrows.erase(std::prev(match.base()));
                }
            }
        }
    }
}

} // namespace claw::frontend
