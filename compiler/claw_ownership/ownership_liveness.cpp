#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/range_literal.h"

#include <algorithm>
#include <functional>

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
// and writing through a `ref mut` carrier (`cell = 5`,
// `cell = Some(...)`)
// is a use, never a kill, exactly as in
// ownership_statements.cpp. That use is recorded after the
// right-hand side, because the store through the carrier
// happens only once the value exists: recording it first
// made the borrow dead inside every branch of the value
// (`cell = if flag { pool.reset(); None } else { ... }`
// released the carrier in the branch, reset dropped the
// payload, and the store then dropped it again). Defining
// a carrier binding is a
// kill of that binding, so a loop-local carrier reborn each
// iteration does not keep the previous iteration's borrow
// alive; a shadowed same-name define or rebind has a
// different binding key and never kills the outer carrier.
//
// The analysis stays conservative, statement-granular, and
// name-based for uses:
//   - a carrier borrow-captured inside a closure body
//     releases at its direct last use only when every one
//     of its tokens has a capture-clone guard still active
//     on the ultimate owner (or that clone has provably
//     ended at a transient call / carrier rebind); without
//     such a clone the carrier's own token is the only
//     guard and stays lexical. A move capture transfers
//     the guard to a clone token tagged with the adopting
//     closure binding the same way;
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
    // innermost last: (name, isMove). Sema's capture list is
    // authoritative: an identifier inside a closure body that
    // is not a capture (a parameter shadowing an outer
    // carrier, a body local, a plain function name) is not a
    // use of the outer binding and records nothing. A borrow
    // capture clones the carrier's guard onto the ultimate
    // owner (ownership_expressions.cpp), so the carrier's
    // own token may release at its direct last use while
    // the clone guards the owner for the closure's life; a
    // move capture transfers the guard to its clone the
    // same way.
    std::vector<std::pair<std::string, bool>> closureCaptures;
    // Parameter names of the closure bodies being walked,
    // innermost last: a parameter shadows any outer capture
    // of the same name for the whole body.
    std::vector<std::string> closureShadowNames;

    std::optional<bool> capturedHere(const std::string& name) const {
        for (auto it = closureCaptures.rbegin();
             it != closureCaptures.rend(); ++it) {
            if (it->first == name) {
                return it->second;
            }
        }
        return std::nullopt;
    }
    bool shadowedHere(const std::string& name) const {
        return std::find(closureShadowNames.begin(),
                         closureShadowNames.end(), name) !=
               closureShadowNames.end();
    }
    bool moveCapturedHere(const std::string& name) const {
        const auto captured = capturedHere(name);
        return captured.has_value() && *captured;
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
        if (inClosure &&
            (shadowedHere(ident->name) ||
             !capturedHere(ident->name).has_value())) {
            // Not a use of an outer binding: a shadowing
            // parameter/local or a plain name. Recording it
            // would pin the same-named outer carrier for the
            // whole scope (the shadow false-reject).
            return;
        }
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
        if (inClosure && !shadowedHere(name)) {
            const auto captured = capturedHere(name);
            if (captured.has_value() && !*captured) {
                // A closure that rebinds the carrier captures
                // it; it may run after any later statement.
                closureMentionedNames.insert(name);
            }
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

    // Deep closure containment through shape fields and
    // choice payloads, mirroring
    // OwnershipChecker::typeContainsFnDeep: a container
    // binding (`Holder`, `Maybe[fn]`) is a carrier whose
    // rebind/define kills its previous capture guard.
    bool containsFnDeep(const ResolvedType& type) const {
        // Shallowest explored depth per distinct type, checked
        // before the parameter walk (mirrors
        // OwnershipChecker::typeContainsFnDeep): the same
        // subterm arrives through both the type argument and
        // the substituted field of a nested generic, and
        // checking after the parameters cost 2^depth.
        std::unordered_map<std::string, int> visiting;
        const std::function<bool(const ResolvedType&, int)> contains =
            [&](const ResolvedType& candidate, int depth) -> bool {
            if (candidate.name == "Fn") {
                return true;
            }
            const std::string key = candidate.describeQualified();
            const auto seen = visiting.find(key);
            if (seen != visiting.end() && seen->second <= depth) {
                return false;
            }
            visiting[key] = depth;
            for (const ResolvedType& param : candidate.params) {
                if (contains(param, depth)) {
                    return true;
                }
            }
            if (depth >= 128 || !semantic) {
                return false;
            }
            ResolvedType base = candidate;
            base.viewKind.clear();
            base.viewScope.clear();
            if (const ShapeInfo* shape =
                    semantic->lookupShapeForType(base)) {
                const auto bindings =
                    buildTypeBindings(shape->typeParams, base.params);
                for (const auto& [fieldName, fieldType] : shape->fields) {
                    (void)fieldName;
                    if (contains(substituteType(fieldType, bindings),
                                 depth + 1)) {
                        return true;
                    }
                }
            }
            if (const ChoiceInfo* choice =
                    semantic->lookupChoiceForType(base)) {
                const auto bindings =
                    buildTypeBindings(choice->typeParams, base.params);
                for (const auto& [tag, variant] : choice->variants) {
                    (void)tag;
                    for (const ResolvedType& payload :
                         variant.payloadTypes) {
                        if (contains(
                                substituteType(payload, bindings),
                                depth + 1)) {
                            return true;
                        }
                    }
                }
            }
            return false;
        };
        return contains(type, 0);
    }

    // A plain `=` rebind of a borrow carrier kills its previous
    // borrow. Compound assignment and writing through a
    // `ref mut` carrier read the carrier instead; both stay
    // uses, for a plain pointee (`cell = 5`) and for an owned
    // one alike (`cell = Some(...)` replaces the owner's slot
    // and drops the old payload there, so the carrier must
    // keep its owner borrowed until the write). This mirrors
    // the writeThroughCarrier predicate in
    // ownership_statements.cpp through the shared sema
    // predicate; classifying only the scalar form as a
    // write-through released the borrow before an intervening
    // `pool.reset()`, which dropped the payload the later
    // write then dropped again.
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
             !containsFnDeep(*targetType))) {
            return false;
        }
        const ResolvedType* valueType =
            assign->value ? semantic->lookupExprType(assign->value.get()) : nullptr;
        const auto* rhsBorrow =
            assign->value
                ? dynamic_cast<const BorrowExpr*>(assign->value.get())
                : nullptr;
        const bool writeThroughRefMut =
            valueType &&
            semantic->isRefMutWriteThrough(
                *targetType, *valueType,
                rhsBorrow && rhsBorrow->isMutable);
        return !writeThroughRefMut;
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
             !containsFnDeep(*type))) {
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

    // A place that directly holds a closure value:
    // `holder.f`, `pair.inner.f`, `fs[0]`. Calling it or
    // copying it into an adopting binding does not let the
    // container escape; a method call (`runner.apply(...)`)
    // is not such a place, so its receiver stays an
    // ordinary (escaping) use.
    bool isDirectClosurePlace(const Expr* node) const {
        if (!semantic || !node) {
            return false;
        }
        const ResolvedType* type = semantic->lookupExprType(node);
        if (!type || type->name != "Fn") {
            return false;
        }
        if (dynamic_cast<const IndexExpr*>(node)) {
            return true;
        }
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(node)) {
            const ResolvedType* objectType =
                semantic->lookupExprType(member->object.get());
            if (!objectType) {
                return false;
            }
            ResolvedType base = *objectType;
            base.viewKind.clear();
            base.viewScope.clear();
            const ShapeInfo* shape =
                semantic->lookupShapeForType(base);
            return shape != nullptr &&
                   shape->fields.count(member->member) != 0;
        }
        return false;
    }

    // Walk a direct closure place with its root binding as
    // a non-escaping use; index expressions are ordinary
    // uses.
    void exprRootAllowed(const Expr* node) {
        if (dynamic_cast<const IdentExpr*>(node)) {
            const bool saved = identUseAllowed;
            identUseAllowed = true;
            expr(node);
            identUseAllowed = saved;
        } else if (const auto* member =
                       dynamic_cast<const MemberExpr*>(node)) {
            exprRootAllowed(member->object.get());
        } else if (const auto* index =
                       dynamic_cast<const IndexExpr*>(node)) {
            exprRootAllowed(index->object.get());
            expr(index->index.get());
        } else if (const auto* borrow =
                       dynamic_cast<const BorrowExpr*>(node)) {
            exprRootAllowed(borrow->target.get());
        } else {
            expr(node);
        }
    }

    // The root binding of a place (`holder.fs`, `bags[0]`,
    // `ref mut box`), or nullptr when the place is rooted
    // at a call/temporary instead of a named binding.
    const IdentExpr* placeRootIdent(const Expr* node) const {
        const Expr* current = node;
        while (current) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(current)) {
                current = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(current)) {
                current = index->object.get();
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(current)) {
                current = borrow->target.get();
            } else {
                break;
            }
        }
        return dynamic_cast<const IdentExpr*>(current);
    }

    // Walk a container place whose root is a local owned
    // binding as a non-escaping use. Storing a closure
    // into such a place (`fs.push(...)`, `holder.f =
    // ...`, a helper's store-effect target `ref mut box`)
    // tags the capture guard with the root binding's key
    // in ownership_calls.cpp / ownership_statements.cpp,
    // so the guard ends at the root's last use exactly
    // like a container literal binding's does; marking
    // the store itself escaping kept the source frozen
    // until the container dropped even after its last
    // call (integrasi33 residual). A parameter/static
    // root has no local binding key and adopts no such
    // guard. A view/carrier root or projection
    // (`r.push(...)` over `r: ref mut Vec[fn]`,
    // `view[0] = ...` over a writable `Span[fn]`) stores
    // through an alias into storage that may outlive the
    // alias -- a parameter container the caller calls
    // after the source changes -- so it stays an ordinary
    // escaping use, as does any place whose root type is
    // unknown.
    void placeRootAllowed(const Expr* node) {
        const IdentExpr* root = placeRootIdent(node);
        bool ownedPlace = root && !root->backendBindingKey.empty() &&
                          semantic != nullptr;
        const Expr* current = node;
        bool outermost = true;
        while (ownedPlace && current) {
            const ResolvedType* type =
                semantic->lookupExprType(current);
            if (!type || type->isUnknown()) {
                ownedPlace = false;
                break;
            }
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(current)) {
                // The handed place itself (`ref mut box`):
                // the borrow is the argument, the owned
                // root under it is what adopts the guard.
                if (!outermost) {
                    ownedPlace = false;
                    break;
                }
                current = borrow->target.get();
            } else if (const auto* member =
                           dynamic_cast<const MemberExpr*>(current)) {
                current = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(current)) {
                current = index->object.get();
            } else if (dynamic_cast<const IdentExpr*>(current)) {
                if (type->isView() ||
                    ownership_detail::isBorrowCarrierType(*type)) {
                    ownedPlace = false;
                }
                break;
            } else {
                ownedPlace = false;
                break;
            }
            outermost = false;
            // Every projection step must stay in owned
            // storage: crossing a view/carrier projection
            // (`holder.view[0] = ...`) stores into the
            // aliased storage, not the root's.
            if (current &&
                !dynamic_cast<const IdentExpr*>(current)) {
                const ResolvedType* stepType =
                    semantic->lookupExprType(current);
                if (!stepType || stepType->isView() ||
                    ownership_detail::isBorrowCarrierType(
                        *stepType)) {
                    ownedPlace = false;
                }
            }
        }
        if (ownedPlace) {
            exprRootAllowed(node);
        } else {
            expr(node);
        }
    }

    // Walk a pick/try scrutinee or scan iterable: the payload
    // or item binding adopts a clone of the container's
    // capture guard (pick/try payload adoption, scan item
    // adoption in ownership_statements.cpp), so reading the
    // container here does not let it escape -- exactly like
    // copying it into an adopting binding. Without this, a
    // `Maybe[fn]` scrutinee and a `Vec[fn]` iterable stayed
    // escaping uses and their guard never released after the
    // pick/scan, even though the payload/item clone guarded
    // every later call. A call scrutinee is ordinary: its
    // arguments may be stored by the callee.
    void scrutineeValue(const Expr* node) {
        if (dynamic_cast<const IdentExpr*>(node)) {
            const bool saved = identUseAllowed;
            identUseAllowed = true;
            expr(node);
            identUseAllowed = saved;
        } else if (dynamic_cast<const MemberExpr*>(node) ||
                   dynamic_cast<const IndexExpr*>(node)) {
            exprRootAllowed(node);
        } else {
            expr(node);
        }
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
        } else if (isDirectClosurePlace(node)) {
            // `val g = holder.f` / `val g = fs[0]`: the new
            // binding adopts the capture tokens
            // (duplicateClosureCaptureTokens clones them
            // onto it), so the container does not escape.
            exprRootAllowed(node);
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
            scrutineeValue(pick->value.get());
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
            const std::optional<MethodSignature> methodSignature =
                semantic ? semantic->lookupMethodSignature(
                               call->callee.get())
                         : std::nullopt;
            if (dynamic_cast<const IdentExpr*>(call->callee.get())) {
                const bool saved = identUseAllowed;
                identUseAllowed = true;
                expr(call->callee.get());
                identUseAllowed = saved;
            } else if (isDirectClosurePlace(call->callee.get())) {
                // `holder.f()` / `fs[0]()`: calling the stored
                // closure cannot keep the container.
                exprRootAllowed(call->callee.get());
            } else if (methodSignature.has_value() &&
                       dynamic_cast<const MemberExpr*>(
                           call->callee.get())) {
                // A named method cannot keep its receiver
                // untracked: a storing builtin (`fs.push(...)`,
                // `arena.alloc(...)`) tags the stored
                // closure's guard with the receiver root, a
                // reading builtin (`fs.len()`, `fs.pop()`)
                // hands any closure it extracts to the
                // result, whose receiving binding adopts a
                // clone, a user method whose store effect
                // names `self` (`holder.stash(...)`) adopts
                // the same way, an unproven summary adopts
                // conservatively onto every `ref mut` target,
                // and a proven non-storing method
                // (`holder.call_it()`) can only call the
                // stored closure, extract it into a
                // clone-guarded place, or return it under
                // its provenance summary. Those receiver
                // uses do not let the container escape; a
                // foreign method has no such summary and
                // stays escaping.
                const auto* member = dynamic_cast<const MemberExpr*>(
                    call->callee.get());
                if (!methodSignature->function.externalInfo
                         .has_value()) {
                    placeRootAllowed(member->object.get());
                } else {
                    expr(member->object.get());
                }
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
                if (semantic) {
                    if (const ResolvedType* argType =
                            semantic->lookupExprType(arg.get());
                        argType && argType->viewKind == "ref mut") {
                        hasRefMutArg = true;
                    }
                }
            }
            const bool argCannotEscape =
                callArgUseAllowed ||
                (dynamic_cast<const IdentExpr*>(call->callee.get()) &&
                 resultType &&
                 !ownership_detail::typeContainsFn(*resultType) &&
                 !hasRefMutArg);
            // A `ref mut` fn-container place handed to a
            // named function or method (`stash(ref text,
            // ref mut box)`, `extract(ref mut box, ref mut
            // out)`) does not let the container escape
            // untracked: a proven store effect tags the
            // stored closure's guard with the target root,
            // an unproven summary adopts conservatively
            // onto every such target, a closure extracted
            // into another place clones its guard there,
            // and a returned closure's provenance binds the
            // receiving binding. The source therefore
            // freezes exactly while the container (or a
            // clone-guarded successor) may still be called,
            // and releases at its last use. A closure callee
            // has no such summary -- it could store the
            // extracted closure into a captured container
            // no clone names -- so its arguments stay
            // escaping, as do foreign arguments.
            const FunctionSignature* callSignature =
                methodSignature.has_value()
                    ? &methodSignature->function
                    : (semantic ? semantic->lookupCallableSignature(
                                      call->callee.get())
                                : nullptr);
            const bool namedCallee =
                callSignature != nullptr &&
                !callSignature->externalInfo.has_value();
            for (const auto& arg : call->args) {
                const ResolvedType* argType =
                    semantic ? semantic->lookupExprType(arg.get())
                             : nullptr;
                if (namedCallee && argType &&
                    argType->viewKind == "ref mut" &&
                    containsFnDeep(*argType)) {
                    placeRootAllowed(arg.get());
                } else if (argType && argType->isPlain() &&
                           dynamic_cast<const IdentExpr*>(
                               arg.get())) {
                    // A plain value (`Id[fn]`, a scalar) is
                    // copied into the call: it holds no
                    // closure the callee could keep, even
                    // when its type mentions `fn` in a type
                    // argument (`arena.try_get(id)`), so the
                    // guard tagged on the binding ends at
                    // this last use like any carrier's.
                    const bool saved = identUseAllowed;
                    identUseAllowed = true;
                    expr(arg.get());
                    identUseAllowed = saved;
                } else if (argCannotEscape &&
                           dynamic_cast<const IdentExpr*>(
                               arg.get())) {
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
            // Sema's capture list is authoritative; only a
            // borrow capture marks the carrier
            // closure-mentioned, and a parameter of the same
            // name shadows the outer carrier in the body.
            const size_t captureDepth = closureCaptures.size();
            const size_t shadowDepth = closureShadowNames.size();
            for (const ClosureCapture& capture : closure->captures) {
                if (!closure->isMove) {
                    closureMentionedNames.insert(capture.name);
                }
                closureCaptures.push_back({capture.name, closure->isMove});
            }
            for (const ClosureParam& param : closure->params) {
                closureShadowNames.push_back(param.name);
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
            closureShadowNames.resize(shadowDepth);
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
            scrutineeValue(pick->value.get());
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
                // carrier (`cell = 5`) reads the carrier
                // binding, and a place target (`bags[0].value
                // = ...`) reads its root place. Both reads
                // happen at the store, after the right-hand
                // side has evaluated, so they are recorded
                // after it: an owner mutation in any branch
                // of the value (`cell = if flag {
                // pool.reset(); None } else { ... }`) then
                // still sees the carrier borrow live, exactly
                // as the same mutation in a preceding
                // statement does. A field/index place target
                // rooted at a local binding (`holder.f =
                // ...`, `fs[0] = ...`) adopts the stored
                // closure's guard on that root, so the root
                // use is non-escaping like a storing
                // method's receiver; a plain ident target
                // (write-through carrier) stays ordinary.
                expr(assign->value.get());
                if (dynamic_cast<const MemberExpr*>(
                        assign->target.get()) ||
                    dynamic_cast<const IndexExpr*>(
                        assign->target.get())) {
                    placeRootAllowed(assign->target.get());
                } else {
                    expr(assign->target.get());
                }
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
            scrutineeValue(tryStmt->expr.get());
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
            scrutineeValue(scan->iterable.get());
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
            scrutineeValue(pick->value.get());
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
        // A borrow carrier, a closure binding, or a container
        // holding a closure (`Holder`, `Vec[fn]`, `Maybe[fn]`)
        // is a carrier: its tagged capture tokens end at its
        // last use exactly like a `ref` carrier's token.
        const bool fnDeep = typeContainsFnDeep(state.type);
        if (state.isClosureCapture || state.backendBindingKey.empty() ||
            (!ownership_detail::isBorrowCarrierType(state.type) &&
             !fnDeep)) {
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
        // A closure-mentioned or escaping carrier may still
        // release its own tokens when every token is guarded
        // by a clone that stays active on the ultimate owner
        // (a borrow-capture clone, a copy/store adoption
        // clone) or whose clone has provably ended (a
        // transient call, a carrier rebind). Without such a
        // clone the carrier's token is the only guard on an
        // owner a stored/returned/captured closure may read
        // after any later statement, so it stays lexical.
        if (closureMentionedNames.count(name) ||
            (fnDeep && escapingUseNames.count(name))) {
            bool guarded = !borrowIds.empty();
            for (const size_t borrowId : borrowIds) {
                if (endedCaptureSourceIds.count(borrowId)) {
                    continue;
                }
                bool descendantActive = false;
                for (const auto& [ownerName, ownerState] : varStates) {
                    (void)ownerName;
                    for (const BorrowToken& active :
                         ownerState.activeBorrows) {
                        if (active.borrowId != borrowId &&
                            std::find(
                                active.reborrowAncestorIds.begin(),
                                active.reborrowAncestorIds.end(),
                                borrowId) !=
                                active.reborrowAncestorIds.end()) {
                            descendantActive = true;
                        }
                    }
                }
                if (!descendantActive) {
                    guarded = false;
                    break;
                }
            }
            if (!guarded) {
                continue;
            }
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
        // The textual shortcut is only sound when no use
        // event sits after this statement in walker order:
        // a write-through target use is recorded after the
        // value it stores, so its span (`cell = if flag {
        // pool.reset(); None } else { ... }`, the target on
        // an earlier line than the branch) is textually
        // before the branch statement while the use itself
        // runs after it. Such a carrier falls through to
        // the flow proof, which sees the deferred use.
        bool useEventAfterStmt = false;
        if (stmtSeq != stmtSequence.end()) {
            if (const auto events = carrierEventsByName.find(name);
                events != carrierEventsByName.end()) {
                useEventAfterStmt = std::any_of(
                    events->second.begin(), events->second.end(),
                    [&](const CarrierLivenessEvent& event) {
                        return event.kind ==
                                CarrierEventKind::Use &&
                            event.sequence > stmtSeq->second;
                    });
            }
        }
        if (!outerCarrierInLoop && !useEventAfterStmt &&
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
        // The released tokens are capture clones whose guard
        // has provably ended on every path from here (last
        // use, or no use before a kill): record their source
        // tokens as ended, exactly as a rebind kill does, so
        // the source carrier (`sa` captured by a closure
        // stored in a loop, its clone released at the loop
        // tail) may release at its own last use instead of
        // staying lexical forever.
        {
            std::vector<BorrowToken> ending;
            for (const auto& [ownerName, ownerState] : varStates) {
                (void)ownerName;
                for (const BorrowToken& active :
                     ownerState.activeBorrows) {
                    if (std::find(carrier.borrowIds.begin(),
                                  carrier.borrowIds.end(),
                                  active.borrowId) !=
                        carrier.borrowIds.end()) {
                        ending.push_back(active);
                    }
                }
            }
            noteCaptureTokensEnded(ending);
        }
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
