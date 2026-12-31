#include "claw_ownership/ownership_borrow_internal.h"
#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <array>
#include <map>
#include <unordered_set>

namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::checkHelperDropMutation(
    CallExpr* call) {
    // A helper that may drop an element of a
    // `ref mut` parameter place (assign over it,
    // pop/remove/replace/reset/insert-duplicate,
    // forward it mutably to a dropping or unknown
    // callee, or call a user method on it) must not
    // receive a place whose ultimate root holds a
    // stored-element guard: the whole-carrier
    // argument (`overwrite(ref mut g)`) reborrows
    // the carrier family exactly, so without this
    // the helper dropped the guarded sibling under
    // its carrier's last call while the direct
    // assign and the field-argument form stayed
    // CAT0202. Growth stores and header reads in
    // the helper stay exact, as does assigning a
    // place whose type holds no fn.
    {
        const auto helperMethod =
            resolveMethodSignature(call->callee.get());
        const FunctionSignature* helperSig =
            helperMethod.has_value()
                ? &helperMethod->function
                : resolveCallSignature(call->callee.get());
        const auto declIt =
            helperSig && !helperSig->identity.empty() &&
                    !(helperMethod.has_value() &&
                      helperMethod->isBuiltin)
                ? fnDeclsByIdentity.find(
                      helperSig->identity)
                : fnDeclsByIdentity.end();
        if (declIt != fnDeclsByIdentity.end() &&
            declIt->second && declIt->second->body) {
            std::vector<Expr*> inputs;
            if (helperMethod.has_value()) {
                if (const auto* member =
                        dynamic_cast<MemberExpr*>(
                            call->callee.get())) {
                    inputs.push_back(member->object.get());
                }
            }
            for (auto& input : call->args) {
                inputs.push_back(input.get());
            }
            const FnDecl* decl = declIt->second;
            if (inputs.size() == decl->params.size()) {
                const auto rootNameOf =
                    [](const Expr* place)
                    -> std::optional<std::string> {
                    const Expr* root = place;
                    while (root) {
                        if (const auto* ident =
                                dynamic_cast<
                                    const IdentExpr*>(
                                    root)) {
                            return ident->name;
                        }
                        if (const auto* member =
                                dynamic_cast<
                                    const MemberExpr*>(
                                    root)) {
                            root = member->object.get();
                        } else if (const auto* index =
                                       dynamic_cast<
                                           const IndexExpr*>(
                                           root)) {
                            root = index->object.get();
                        } else if (const auto* borrow =
                                       dynamic_cast<
                                           const BorrowExpr*>(
                                           root)) {
                            root = borrow->target.get();
                        } else {
                            return std::nullopt;
                        }
                    }
                    return std::nullopt;
                };
                // A generic place spelling (`Vec[T]`)
                // may hold an fn element at the call
                // site even though the spelling names
                // none: the guarded check at the call
                // already proved the actual place
                // holds a stored element, so a generic
                // parameter counts as fn-holding here
                // (integrasi58 audit: a generic helper
                // popping, assigning over, or
                // discard-overwriting an intermediate
                // container passed check where the
                // plain helper conflicts).
                const std::function<bool(
                    const ResolvedType&)>
                    mayHoldFn =
                        [this](const ResolvedType& type) {
                    std::function<bool(
                        const ResolvedType&)>
                        hasGeneric =
                            [&](const ResolvedType& t) {
                        if (t.isGeneric) {
                            return true;
                        }
                        for (const ResolvedType& param :
                             t.params) {
                            if (hasGeneric(param)) {
                                return true;
                            }
                        }
                        return false;
                    };
                    return typeContainsFnDeep(type) ||
                           hasGeneric(type);
                };
                // May this body drop an element of the
                // named parameter place (or an alias
                // of it)? Conservative on forwarding
                // to an unknown callee and on user
                // methods over an fn-holding place;
                // exact on growth/header builtins and
                // on places holding no fn.
                const std::function<bool(
                    const FnDecl*, const std::string&,
                    std::set<std::string>&, bool)>
                    bodyMayDrop =
                        [&](const FnDecl* fn,
                            const std::string& param,
                            std::set<std::string>&
                                visited,
                            bool ignoreDiagnosed)
                        -> bool {
                    if (!fn || !fn->body) {
                        return true;
                    }
                    std::set<std::string> aliases{param};
                    // Aliases whose Span provenance is
                    // not proven unique because the
                    // parameter itself is a plain
                    // `Span[T]` / `Maybe[Span[T]]`
                    // wrapper forwarded into this
                    // helper (integrasi63 residual):
                    // assigning through one is already
                    // rejected in this body ("not
                    // proven to be the unique mutable
                    // view"), so in ignoreDiagnosed
                    // mode that assign is not a second
                    // dropping operation for the
                    // guarded call to report again.
                    // A view derived from a `ref mut`
                    // place is proven and never lands
                    // here.
                    std::set<std::string>
                        unprovenAliases;
                    for (const FnParam& fnParam :
                         fn->params) {
                        if (fnParam.name != param ||
                            !fnParam.type) {
                            continue;
                        }
                        const TypeNode& type =
                            *fnParam.type;
                        const bool plainSpan =
                            type.name == "Span" &&
                            type.viewKind != "ref mut";
                        const bool plainWrapper =
                            (type.name == "Maybe" ||
                             type.name == "Result") &&
                            !type.params.empty() &&
                            type.params.front()->name ==
                                "Span" &&
                            type.params.front()
                                    ->viewKind !=
                                "ref mut";
                        if (plainSpan || plainWrapper) {
                            unprovenAliases.insert(
                                param);
                        }
                    }
                    // Closure bindings whose body
                    // returns a derived view: calling
                    // one hands back the same view.
                    // A closure returning an
                    // unproven view also sits in
                    // unprovenAliases under its own
                    // name, so its call result is
                    // unproven exactly as the
                    // parameter it captured
                    // (integrasi64 residual).
                    std::set<std::string> closureViewFns;
                    const auto rootUnproven =
                        [&](const Expr* expr) {
                            if (const auto* call =
                                    dynamic_cast<
                                        const CallExpr*>(
                                        expr)) {
                                if (const auto* callee =
                                        dynamic_cast<
                                            const IdentExpr*>(
                                            call->callee
                                                .get())) {
                                    return closureViewFns
                                               .count(
                                                   callee
                                                       ->name) &&
                                        unprovenAliases
                                                .count(
                                                    callee
                                                        ->name) !=
                                            0;
                                }
                                if (const auto* closure =
                                        dynamic_cast<
                                            const ClosureExpr*>(
                                            call->callee
                                                .get())) {
                                    for (const auto&
                                             capture :
                                         closure
                                             ->captures) {
                                        if (unprovenAliases
                                                .count(
                                                    capture
                                                        .name)) {
                                            return true;
                                        }
                                    }
                                    return false;
                                }
                            }
                            const auto root =
                                rootNameOf(expr);
                            return root.has_value() &&
                                unprovenAliases.count(
                                    *root) != 0;
                        };
                    // Bindings holding a `Maybe` /
                    // `Result` of a derived view (a
                    // bound `get_mut` / `try_get_mut`
                    // result kept for a later `pick`):
                    // the pick payload aliases the
                    // element, while rebinding the
                    // wrapper itself drops no element.
                    std::set<std::string> wrappers;
                    // A view derived from the parameter
                    // place (`kept.get_mut(...)` /
                    // `try_get_mut(...)` slot,
                    // `kept.span()` view, or a copy of
                    // such a view binding) aliases the
                    // same element: assigning through
                    // it drops the element exactly as
                    // assigning the place does
                    // (integrasi59 audit: a helper
                    // overwriting through a Map
                    // `get_mut` slot or a Vec `span`
                    // view passed check on an
                    // intermediate container where the
                    // direct form conflicts, plain and
                    // generic alike). The view may
                    // also arrive wrapped or computed:
                    // bound in a `Maybe` / `Result`
                    // for a later `pick`, produced by
                    // an `if` / `pick` expression tail,
                    // wrapped in `Some` / `Ok`, or
                    // returned by a local closure
                    // (integrasi60 audit: each of
                    // those forms passed check on the
                    // integrasi59 basis, as did
                    // forwarding a bound wrapper to a
                    // dropping helper). A
                    // `try_span(...)` wrapper picked
                    // for its view, a closure whose
                    // block body returns the view
                    // (a `return` tail, a local
                    // binding handed back, a branch
                    // return), and an alias copy of
                    // such a closure are the same
                    // view again (integrasi61 audit:
                    // each passed check, mir-check,
                    // and native build on the
                    // integrasi60 basis while the
                    // carrier read after the drop).
                    std::function<bool(const Expr*)>
                        derivedView;
                    std::function<bool(
                        const ClosureExpr*)>
                        closureReturnsDerived;
                    std::function<bool(
                        const BlockStmt*)>
                        blockReturnsDerived;
                    const auto isViewValue =
                        [this](const Expr* expr) {
                            const ResolvedType type =
                                typeOfExpr(expr);
                            return type.isView() ||
                                   !type.viewKind
                                        .empty() ||
                                   type.name == "Span";
                        };
                    const std::function<bool(
                        const BlockStmt*)>
                        tailDerived =
                            [&](const BlockStmt* block)
                                -> bool {
                        if (!block ||
                            block->statements.empty()) {
                            return false;
                        }
                        const auto* tail =
                            dynamic_cast<
                                const ExprStmt*>(
                                block->statements.back()
                                    .get());
                        return tail &&
                               derivedView(
                                   tail->expr.get());
                    };
                    derivedView =
                        [&](const Expr* expr) -> bool {
                        if (!expr) {
                            return false;
                        }
                        if (const auto* ident =
                                dynamic_cast<
                                    const IdentExpr*>(
                                    expr)) {
                            return aliases.count(
                                       ident->name) ||
                                   wrappers.count(
                                       ident->name);
                        }
                        if (const auto* borrow =
                                dynamic_cast<
                                    const BorrowExpr*>(
                                    expr)) {
                            const auto root =
                                rootNameOf(
                                    borrow->target
                                        .get());
                            return root.has_value() &&
                                   aliases.count(
                                       *root);
                        }
                        if (const auto* ifExpr =
                                dynamic_cast<
                                    const IfExpr*>(expr)) {
                            return tailDerived(
                                       ifExpr->thenBlock
                                           .get()) ||
                                   tailDerived(
                                       ifExpr->elseBlock
                                           .get());
                        }
                        if (const auto* pickExpr =
                                dynamic_cast<
                                    const PickExpr*>(
                                    expr)) {
                            const bool scrutinee =
                                derivedView(
                                    pickExpr->value
                                        .get());
                            for (const auto& branch :
                                 pickExpr->branches) {
                                if (tailDerived(
                                        branch.body
                                            .get())) {
                                    return true;
                                }
                                // A branch handing its
                                // payload of a derived
                                // scrutinee back out.
                                if (scrutinee &&
                                    branch.body &&
                                    !branch.body
                                         ->statements
                                         .empty()) {
                                    const auto* tail =
                                        dynamic_cast<
                                            const ExprStmt*>(
                                            branch.body
                                                ->statements
                                                .back()
                                                .get());
                                    const auto* tailIdent =
                                        tail ? dynamic_cast<
                                                   const IdentExpr*>(
                                                   tail->expr
                                                       .get())
                                             : nullptr;
                                    if (tailIdent &&
                                        std::find(
                                            branch.bindings
                                                .begin(),
                                            branch.bindings
                                                .end(),
                                            tailIdent
                                                ->name) !=
                                            branch.bindings
                                                .end()) {
                                        return true;
                                    }
                                }
                            }
                            return false;
                        }
                        if (const auto* call =
                                dynamic_cast<
                                    const CallExpr*>(
                                    expr)) {
                            if (const auto* member =
                                    dynamic_cast<
                                        const MemberExpr*>(
                                        call->callee
                                            .get())) {
                                if (member->member !=
                                        "get_mut" &&
                                    member->member !=
                                        "try_get_mut" &&
                                    member->member !=
                                        "span" &&
                                    member->member !=
                                        "try_span") {
                                    return false;
                                }
                                const auto root =
                                    rootNameOf(
                                        member->object
                                            .get());
                                return root.has_value() &&
                                       aliases.count(
                                           *root);
                            }
                            if (const auto* callee =
                                    dynamic_cast<
                                        const IdentExpr*>(
                                        call->callee
                                            .get())) {
                                if ((callee->name ==
                                         "Some" ||
                                     callee->name ==
                                         "Ok") &&
                                    call->args.size() ==
                                        1) {
                                    return derivedView(
                                        call->args[0]
                                            .get());
                                }
                                return closureViewFns
                                    .count(callee->name);
                            }
                            if (const auto* closure =
                                    dynamic_cast<
                                        const ClosureExpr*>(
                                        call->callee
                                            .get())) {
                                return closureReturnsDerived(
                                    closure);
                            }
                            return false;
                        }
                        return false;
                    };
                    // Does a closure hand a derived
                    // view back out? An expression
                    // body is judged directly; a
                    // block body may bind the view
                    // locally and `return` it, tail
                    // it, or return it from a
                    // branch, so the block walk
                    // tracks its own derived
                    // bindings (removed again on
                    // exit) and judges every return
                    // and the block tail. A nested
                    // closure's returns are its own:
                    // only a call of a remembered
                    // view closure counts.
                    blockReturnsDerived =
                        [&](const BlockStmt* block)
                            -> bool {
                        if (!block) {
                            return false;
                        }
                        // Shadowing is scoped
                        // (integrasi62 residual): a
                        // binding in this block that
                        // reuses an outer alias name
                        // for a disjoint view replaces
                        // the alias for the rest of
                        // the block, and the outer
                        // alias returns on exit. The
                        // first touch of a name saves
                        // its outer presence.
                        std::map<
                            std::string,
                            std::array<bool, 3>>
                            savedNames;
                        const auto touchName =
                            [&](const std::string&
                                    name) {
                                if (!savedNames.count(
                                        name)) {
                                    savedNames[name] = {
                                        aliases.count(
                                            name) != 0,
                                        wrappers.count(
                                            name) != 0,
                                        closureViewFns
                                                .count(
                                                    name) !=
                                            0};
                                }
                                aliases.erase(name);
                                wrappers.erase(name);
                                closureViewFns.erase(
                                    name);
                            };
                        const auto noteLocal =
                            [&](const std::string& name,
                                const Expr* value) {
                            if (name.empty() ||
                                name == "_") {
                                return;
                            }
                            // Judge the value against
                            // the outer names first
                            // (`val v = v` copies the
                            // outer alias), then the
                            // binding shadows them.
                            enum class Kind {
                                None,
                                Alias,
                                Wrapper,
                                Closure
                            };
                            Kind kind = Kind::None;
                            if (value) {
                                if (const auto* closure =
                                        dynamic_cast<
                                            const ClosureExpr*>(
                                            value)) {
                                    if (closureReturnsDerived(
                                            closure)) {
                                        kind =
                                            Kind::Closure;
                                    }
                                } else if (
                                    const auto* ident =
                                        dynamic_cast<
                                            const IdentExpr*>(
                                            value);
                                    ident &&
                                    closureViewFns.count(
                                        ident->name)) {
                                    kind = Kind::Closure;
                                } else if (derivedView(
                                               value)) {
                                    const ResolvedType
                                        type =
                                            typeOfExpr(
                                                value);
                                    if (type.name ==
                                            "Maybe" ||
                                        type.name ==
                                            "Result") {
                                        kind =
                                            Kind::Wrapper;
                                    } else if (
                                        isViewValue(
                                            value)) {
                                        kind =
                                            Kind::Alias;
                                    }
                                }
                            }
                            touchName(name);
                            if (kind == Kind::Alias) {
                                aliases.insert(name);
                            } else if (kind ==
                                       Kind::Wrapper) {
                                wrappers.insert(name);
                            } else if (kind ==
                                       Kind::Closure) {
                                closureViewFns.insert(
                                    name);
                            }
                        };
                        bool returns = false;
                        for (size_t i = 0;
                             i <
                                 block->statements
                                     .size() &&
                             !returns;
                             ++i) {
                            const Stmt* stmt =
                                block->statements[i]
                                    .get();
                            const bool last =
                                i + 1 ==
                                block->statements
                                    .size();
                            if (const auto* bind =
                                    dynamic_cast<
                                        const BindingStmt*>(
                                        stmt)) {
                                noteLocal(
                                    bind->name,
                                    bind->value.get());
                            } else if (
                                const auto* assign =
                                    dynamic_cast<
                                        const AssignStmt*>(
                                        stmt)) {
                                if (const auto* target =
                                        dynamic_cast<
                                            const IdentExpr*>(
                                            assign->target
                                                .get())) {
                                    noteLocal(
                                        target->name,
                                        assign->value
                                            .get());
                                }
                            } else if (
                                const auto* ret =
                                    dynamic_cast<
                                        const ReturnStmt*>(
                                        stmt)) {
                                returns = derivedView(
                                    ret->value.get());
                            } else if (
                                const auto* exprStmt =
                                    dynamic_cast<
                                        const ExprStmt*>(
                                        stmt)) {
                                returns = last &&
                                    derivedView(
                                        exprStmt->expr
                                            .get());
                            } else if (
                                const auto* inner =
                                    dynamic_cast<
                                        const BlockStmt*>(
                                        stmt)) {
                                returns =
                                    blockReturnsDerived(
                                        inner);
                            } else if (
                                const auto* ifStmt =
                                    dynamic_cast<
                                        const IfStmt*>(
                                        stmt)) {
                                returns =
                                    blockReturnsDerived(
                                        ifStmt->thenBlock
                                            .get()) ||
                                    blockReturnsDerived(
                                        ifStmt->elseBlock
                                            .get());
                            } else if (
                                const auto* loop =
                                    dynamic_cast<
                                        const LoopStmt*>(
                                        stmt)) {
                                returns =
                                    blockReturnsDerived(
                                        loop->body.get());
                            } else if (
                                const auto* scan =
                                    dynamic_cast<
                                        const ScanStmt*>(
                                        stmt)) {
                                const bool itemAlias =
                                    derivedView(
                                        scan->iterable
                                            .get());
                                const std::array<bool, 3>
                                    itemSaved = {
                                        aliases.count(
                                            scan
                                                ->itemName) !=
                                            0,
                                        wrappers.count(
                                            scan
                                                ->itemName) !=
                                            0,
                                        closureViewFns
                                                .count(
                                                    scan->itemName) !=
                                            0};
                                touchName(
                                    scan->itemName);
                                if (itemAlias) {
                                    aliases.insert(
                                        scan->itemName);
                                }
                                returns =
                                    blockReturnsDerived(
                                        scan->body.get());
                                touchName(
                                    scan->itemName);
                                if (itemSaved[0]) {
                                    aliases.insert(
                                        scan->itemName);
                                }
                                if (itemSaved[1]) {
                                    wrappers.insert(
                                        scan->itemName);
                                }
                                if (itemSaved[2]) {
                                    closureViewFns
                                        .insert(
                                            scan
                                                ->itemName);
                                }
                            } else if (
                                const auto* scope =
                                    dynamic_cast<
                                        const ScopeStmt*>(
                                        stmt)) {
                                returns =
                                    blockReturnsDerived(
                                        scope->body
                                            .get());
                            } else if (
                                const auto* pick =
                                    dynamic_cast<
                                        const PickStmt*>(
                                        stmt)) {
                                const bool slotPayload =
                                    derivedView(
                                        pick->value
                                            .get());
                                for (const auto&
                                         branch :
                                     pick->branches) {
                                    std::map<
                                        std::string,
                                        std::array<
                                            bool, 3>>
                                        branchSaved;
                                    for (const auto&
                                             name :
                                         branch
                                             .bindings) {
                                        branchSaved
                                            [name] = {
                                            aliases
                                                    .count(
                                                        name) !=
                                                0,
                                            wrappers
                                                    .count(
                                                        name) !=
                                                0,
                                            closureViewFns
                                                    .count(
                                                        name) !=
                                                0};
                                        touchName(name);
                                        if (slotPayload) {
                                            aliases
                                                .insert(
                                                    name);
                                        }
                                    }
                                    returns =
                                        blockReturnsDerived(
                                            branch.body
                                                .get());
                                    for (const auto&
                                             [name,
                                              saved] :
                                         branchSaved) {
                                        touchName(name);
                                        if (saved[0]) {
                                            aliases
                                                .insert(
                                                    name);
                                        }
                                        if (saved[1]) {
                                            wrappers
                                                .insert(
                                                    name);
                                        }
                                        if (saved[2]) {
                                            closureViewFns
                                                .insert(
                                                    name);
                                        }
                                    }
                                    if (returns) {
                                        break;
                                    }
                                }
                            } else if (
                                const auto* tryStmt =
                                    dynamic_cast<
                                        const TryStmt*>(
                                        stmt)) {
                                if (!tryStmt->name
                                         .empty()) {
                                    const bool derived =
                                        derivedView(
                                            tryStmt->expr
                                                .get());
                                    touchName(
                                        tryStmt->name);
                                    if (derived) {
                                        aliases.insert(
                                            tryStmt
                                                ->name);
                                    }
                                }
                                returns =
                                    blockReturnsDerived(
                                        tryStmt->failBlock
                                            .get());
                            } else if (
                                const auto* raw =
                                    dynamic_cast<
                                        const RawStmt*>(
                                        stmt)) {
                                returns =
                                    blockReturnsDerived(
                                        raw->body.get());
                            }
                        }
                        for (const auto& [name,
                                          saved] :
                             savedNames) {
                            aliases.erase(name);
                            wrappers.erase(name);
                            closureViewFns.erase(name);
                            if (saved[0]) {
                                aliases.insert(name);
                            }
                            if (saved[1]) {
                                wrappers.insert(name);
                            }
                            if (saved[2]) {
                                closureViewFns.insert(
                                    name);
                            }
                        }
                        return returns;
                    };
                    closureReturnsDerived =
                        [&](const ClosureExpr* closure)
                            -> bool {
                        if (!closure) {
                            return false;
                        }
                        // A closure parameter shadows
                        // an outer alias of the same
                        // name inside the body.
                        std::map<std::string,
                                 std::array<bool, 3>>
                            paramSaved;
                        for (const ClosureParam& param :
                             closure->params) {
                            paramSaved[param.name] = {
                                aliases.count(
                                    param.name) != 0,
                                wrappers.count(
                                    param.name) != 0,
                                closureViewFns.count(
                                    param.name) != 0};
                            aliases.erase(param.name);
                            wrappers.erase(param.name);
                            closureViewFns.erase(
                                param.name);
                        }
                        const bool returns =
                            (closure->bodyExpr &&
                             derivedView(
                                 closure->bodyExpr
                                     .get())) ||
                            blockReturnsDerived(
                                closure->bodyBlock
                                    .get());
                        for (const auto& [name,
                                          saved] :
                             paramSaved) {
                            aliases.erase(name);
                            wrappers.erase(name);
                            closureViewFns.erase(name);
                            if (saved[0]) {
                                aliases.insert(name);
                            }
                            if (saved[1]) {
                                wrappers.insert(name);
                            }
                            if (saved[2]) {
                                closureViewFns.insert(
                                    name);
                            }
                        }
                        return returns;
                    };
                    // Record a binding (or rebind)
                    // whose value is a derived view:
                    // a `Maybe` / `Result` wrapper
                    // goes to `wrappers` (its pick
                    // payload aliases, rebinding it
                    // drops nothing), a plain view
                    // to `aliases`. A closure whose
                    // body returns a derived view is
                    // remembered so calling it counts
                    // as deriving the view.
                    const auto noteDerivedBinding =
                        [&](const std::string& name,
                            const Expr* value) {
                        // Judge the value against the
                        // outer names, then the
                        // binding/rebind replaces any
                        // alias the name held: a
                        // disjoint rebind (`v =
                        // other.span()`) is no longer
                        // the derived view
                        // (integrasi62 residual).
                        enum class Kind {
                            None,
                            Alias,
                            Wrapper,
                            Closure
                        };
                        Kind kind = Kind::None;
                        if (value) {
                            if (const auto* closure =
                                    dynamic_cast<
                                        const ClosureExpr*>(
                                        value)) {
                                if (closureReturnsDerived(
                                        closure)) {
                                    kind = Kind::Closure;
                                }
                            } else if (
                                const auto* ident =
                                    dynamic_cast<
                                        const IdentExpr*>(
                                        value);
                                ident &&
                                closureViewFns.count(
                                    ident->name)) {
                                // An alias copy of a
                                // view closure hands
                                // the same view back
                                // when called.
                                kind = Kind::Closure;
                            } else if (derivedView(
                                           value)) {
                                const ResolvedType type =
                                    typeOfExpr(value);
                                if (type.name ==
                                        "Maybe" ||
                                    type.name ==
                                        "Result") {
                                    kind =
                                        Kind::Wrapper;
                                } else if (isViewValue(
                                               value)) {
                                    kind = Kind::Alias;
                                }
                            }
                        }
                        aliases.erase(name);
                        wrappers.erase(name);
                        closureViewFns.erase(name);
                        unprovenAliases.erase(name);
                        if (kind == Kind::Alias) {
                            aliases.insert(name);
                            if (rootUnproven(value)) {
                                unprovenAliases.insert(
                                    name);
                            }
                        } else if (kind ==
                                   Kind::Wrapper) {
                            wrappers.insert(name);
                            if (rootUnproven(value)) {
                                unprovenAliases.insert(
                                    name);
                            }
                        } else if (kind ==
                                   Kind::Closure) {
                            closureViewFns.insert(name);
                            // A closure handing back
                            // the unproven parameter
                            // view (captured, or an
                            // alias copy of such a
                            // closure) makes its call
                            // result unproven too.
                            bool unproven = false;
                            if (const auto* closure =
                                    dynamic_cast<
                                        const ClosureExpr*>(
                                        value)) {
                                for (const auto&
                                         capture :
                                     closure->captures) {
                                    unproven =
                                        unproven ||
                                        unprovenAliases
                                                .count(
                                                    capture
                                                        .name) !=
                                            0;
                                }
                            } else if (
                                const auto* ident =
                                    dynamic_cast<
                                        const IdentExpr*>(
                                        value)) {
                                unproven =
                                    unprovenAliases
                                            .count(
                                                ident
                                                    ->name) !=
                                        0;
                            }
                            if (unproven) {
                                unprovenAliases.insert(
                                    name);
                            }
                        }
                    };
                    std::function<bool(const Stmt*)>
                        walkStmt;
                    const std::function<bool(const Expr*)>
                        walkExpr =
                            [&](const Expr* expr) -> bool {
                        if (!expr) {
                            return false;
                        }
                        if (const auto* inner =
                                dynamic_cast<
                                    const CallExpr*>(
                                    expr)) {
                            if (const auto* member =
                                    dynamic_cast<
                                        const MemberExpr*>(
                                        inner->callee
                                            .get())) {
                                const auto recvRoot =
                                    rootNameOf(
                                        member->object
                                            .get());
                                const bool recvAlias =
                                    recvRoot.has_value() &&
                                    aliases.count(
                                        *recvRoot);
                                const auto innerMethod =
                                    resolveMethodSignature(
                                        inner->callee
                                            .get());
                                const bool builtin =
                                    innerMethod
                                        .has_value() &&
                                    innerMethod
                                        ->isBuiltin;
                                static const std::
                                    unordered_set<
                                        std::string>
                                        extracting = {
                                            "pop",
                                            "remove",
                                            "replace",
                                            "reset",
                                            "insert"};
                                if (recvAlias &&
                                    mayHoldFn(
                                        typeOfExpr(
                                            member->object
                                                .get())) &&
                                    (!builtin ||
                                     extracting.count(
                                         member
                                             ->member))) {
                                    return true;
                                }
                            }
                            // Forwarding the place
                            // mutably (or by value) to
                            // another callee.
                            const auto innerMethod2 =
                                resolveMethodSignature(
                                    inner->callee.get());
                            const FunctionSignature*
                                innerSig =
                                    innerMethod2
                                            .has_value()
                                        ? &innerMethod2
                                               ->function
                                        : resolveCallSignature(
                                              inner->callee
                                                  .get());
                            const FnDecl* innerDecl =
                                nullptr;
                            if (innerSig &&
                                !innerSig->identity
                                     .empty() &&
                                !(innerMethod2
                                      .has_value() &&
                                  innerMethod2
                                      ->isBuiltin)) {
                                const auto it2 =
                                    fnDeclsByIdentity
                                        .find(innerSig
                                                  ->identity);
                                if (it2 !=
                                    fnDeclsByIdentity
                                        .end()) {
                                    innerDecl =
                                        it2->second;
                                }
                            }
                            std::vector<const Expr*>
                                innerInputs;
                            if (innerMethod2
                                    .has_value()) {
                                if (const auto* member =
                                        dynamic_cast<
                                            const MemberExpr*>(
                                            inner->callee
                                                .get())) {
                                    innerInputs
                                        .push_back(
                                            member->object
                                                .get());
                                }
                            }
                            for (const auto& input :
                                 inner->args) {
                                innerInputs.push_back(
                                    input.get());
                            }
                            for (size_t i = 0;
                                 i < innerInputs.size();
                                 ++i) {
                                const Expr* input =
                                    innerInputs[i];
                                const auto* borrow =
                                    dynamic_cast<
                                        const BorrowExpr*>(
                                        input);
                                const Expr* place =
                                    borrow
                                        ? borrow->target
                                              .get()
                                        : input;
                                const auto placeRoot =
                                    rootNameOf(place);
                                // Forwarding a derived
                                // view or its bound
                                // wrapper hands the
                                // element over exactly
                                // as forwarding the
                                // place does.
                                const bool derivedHand =
                                    derivedView(input) &&
                                    !(borrow &&
                                      !borrow->isMutable);
                                if (!derivedHand &&
                                    (!placeRoot
                                          .has_value() ||
                                     !aliases.count(
                                         *placeRoot))) {
                                    continue;
                                }
                                const bool mutableHand =
                                    (borrow &&
                                     borrow->isMutable) ||
                                    typeOfExpr(input)
                                            .viewKind ==
                                        "ref mut";
                                const bool byValue =
                                    !borrow &&
                                    typeOfExpr(input)
                                        .viewKind.empty();
                                if (!derivedHand &&
                                    !mutableHand &&
                                    !byValue) {
                                    continue;
                                }
                                if (!mayHoldFn(
                                        typeOfExpr(
                                            place))) {
                                    continue;
                                }
                                if (innerDecl &&
                                    innerDecl->body &&
                                    i <
                                        innerDecl->params
                                            .size()) {
                                    const std::string
                                        key =
                                            innerSig
                                                ->identity +
                                            "|" +
                                            innerDecl
                                                ->params[i]
                                                .name;
                                    if (visited.count(
                                            key)) {
                                        return true;
                                    }
                                    visited.insert(key);
                                    if (bodyMayDrop(
                                            innerDecl,
                                            innerDecl
                                                ->params[i]
                                                .name,
                                            visited,
                                            ignoreDiagnosed)) {
                                        return true;
                                    }
                                } else if (!innerMethod2
                                                .has_value() ||
                                           !innerMethod2
                                                ->isBuiltin) {
                                    // Unknown callee may
                                    // drop the element.
                                    // (A builtin receiver
                                    // was judged above;
                                    // builtin arguments
                                    // are values it
                                    // stores or reads.)
                                    if (!(innerMethod2
                                              .has_value() &&
                                          i == 0)) {
                                        return true;
                                    }
                                }
                            }
                            for (const auto& input :
                                 inner->args) {
                                if (walkExpr(
                                        input.get())) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (const auto* member =
                                dynamic_cast<
                                    const MemberExpr*>(
                                    expr)) {
                            return walkExpr(
                                member->object.get());
                        }
                        if (const auto* index =
                                dynamic_cast<
                                    const IndexExpr*>(
                                    expr)) {
                            return walkExpr(
                                       index->object
                                           .get()) ||
                                walkExpr(
                                    index->index.get());
                        }
                        if (const auto* borrow =
                                dynamic_cast<
                                    const BorrowExpr*>(
                                    expr)) {
                            return walkExpr(
                                borrow->target.get());
                        }
                        if (const auto* binary =
                                dynamic_cast<
                                    const BinaryExpr*>(
                                    expr)) {
                            return walkExpr(
                                       binary->left
                                           .get()) ||
                                walkExpr(
                                    binary->right.get());
                        }
                        if (const auto* unary =
                                dynamic_cast<
                                    const UnaryExpr*>(
                                    expr)) {
                            return walkExpr(
                                unary->operand.get());
                        }
                        if (const auto* tuple =
                                dynamic_cast<
                                    const TupleExpr*>(
                                    expr)) {
                            for (const auto& element :
                                 tuple->elements) {
                                if (walkExpr(
                                        element.get())) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (const auto* array =
                                dynamic_cast<
                                    const ArrayExpr*>(
                                    expr)) {
                            for (const auto& element :
                                 array->elements) {
                                if (walkExpr(
                                        element.get())) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (const auto* shape =
                                dynamic_cast<
                                    const ShapeInitExpr*>(
                                    expr)) {
                            for (const auto& field :
                                 shape->fields) {
                                if (walkExpr(
                                        field.value
                                            .get())) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (const auto* closure =
                                dynamic_cast<
                                    const ClosureExpr*>(
                                    expr)) {
                            // A closure body that
                            // assigns over the
                            // captured place drops
                            // the element when
                            // called; judged with
                            // the same walk. A
                            // parameter shadows an
                            // outer alias of the same
                            // name inside the body.
                            const auto savedAliases =
                                aliases;
                                const auto savedUnproven =
                                    unprovenAliases;
                            const auto savedWrappers =
                                wrappers;
                            const auto savedClosures =
                                closureViewFns;
                            for (const ClosureParam&
                                     param :
                                 closure->params) {
                                aliases.erase(
                                    param.name);
                                wrappers.erase(
                                    param.name);
                                closureViewFns.erase(
                                    param.name);
                                unprovenAliases.erase(
                                    param.name);
                            }
                            const bool drops =
                                (closure->bodyExpr &&
                                 walkExpr(
                                     closure->bodyExpr
                                         .get())) ||
                                (closure->bodyBlock &&
                                 walkStmt(
                                     closure->bodyBlock
                                         .get()));
                            aliases = savedAliases;
                                unprovenAliases =
                                    savedUnproven;
                            wrappers = savedWrappers;
                            closureViewFns =
                                savedClosures;
                            return drops;
                        }
                        if (const auto* fstring =
                                dynamic_cast<
                                    const FStringExpr*>(
                                    expr)) {
                            for (const auto& part :
                                 fstring->parts) {
                                if (part.expr &&
                                    walkExpr(
                                        part.expr.get())) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (const auto* ifExpr =
                                dynamic_cast<
                                    const IfExpr*>(
                                    expr)) {
                            return walkExpr(
                                       ifExpr->condition
                                           .get()) ||
                                walkStmt(
                                    ifExpr->thenBlock
                                        .get()) ||
                                walkStmt(
                                    ifExpr->elseBlock
                                        .get());
                        }
                        if (const auto* pickExpr =
                                dynamic_cast<
                                    const PickExpr*>(
                                    expr)) {
                            if (walkExpr(
                                    pickExpr->value
                                        .get())) {
                                return true;
                            }
                            const bool slotPayload =
                                derivedView(
                                    pickExpr->value
                                        .get());
                            for (const auto& branch :
                                 pickExpr->branches) {
                                const auto savedAliases =
                                    aliases;
                                    const auto savedUnproven =
                                        unprovenAliases;
                                const auto savedWrappers =
                                    wrappers;
                                const auto
                                    savedClosures =
                                        closureViewFns;
                                for (const auto& name :
                                     branch.bindings) {
                                    aliases.erase(name);
                                    wrappers.erase(name);
                                    closureViewFns
                                        .erase(name);
                                    unprovenAliases
                                        .erase(name);
                                    if (slotPayload) {
                                        aliases.insert(
                                            name);
                                        if (rootUnproven(
                                                pickExpr->value
                                                    .get())) {
                                            unprovenAliases
                                                .insert(
                                                    name);
                                        }
                                    }
                                }
                                const bool drops =
                                    walkStmt(
                                        branch.body
                                            .get());
                                aliases = savedAliases;
                                unprovenAliases =
                                    savedUnproven;
                                wrappers =
                                    savedWrappers;
                                closureViewFns =
                                    savedClosures;
                                if (drops) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        return false;
                    };
                    walkStmt =
                        [&](const Stmt* stmt) -> bool {
                        if (!stmt) {
                            return false;
                        }
                        if (const auto* block =
                                dynamic_cast<
                                    const BlockStmt*>(
                                    stmt)) {
                            // Bindings in a block
                            // shadow outer aliases for
                            // that block only: a
                            // disjoint view bound in an
                            // inner block is not the
                            // derived view, and the
                            // outer alias returns on
                            // exit (integrasi62
                            // residual).
                            const auto savedAliases =
                                aliases;
                                const auto savedUnproven =
                                    unprovenAliases;
                            const auto savedWrappers =
                                wrappers;
                            const auto savedClosures =
                                closureViewFns;
                            bool drops = false;
                            for (const auto& inner :
                                 block->statements) {
                                if (walkStmt(
                                        inner.get())) {
                                    drops = true;
                                    break;
                                }
                            }
                            aliases = savedAliases;
                                unprovenAliases =
                                    savedUnproven;
                            wrappers = savedWrappers;
                            closureViewFns =
                                savedClosures;
                            return drops;
                        }
                        if (const auto* assign =
                                dynamic_cast<
                                    const AssignStmt*>(
                                    stmt)) {
                            const auto targetRoot =
                                rootNameOf(
                                    assign->target
                                        .get());
                            // Rebinding a Span, a
                            // shared-view binding, or
                            // a `Maybe` / `Result`
                            // wrapper of a view itself
                            // drops no element;
                            // assigning through a
                            // `ref mut` slot or into a
                            // view element does.
                            const ResolvedType
                                targetType = typeOfExpr(
                                    assign->target.get());
                            const auto* targetIdent0 =
                                dynamic_cast<
                                    const IdentExpr*>(
                                    assign->target
                                        .get());
                            const bool viewRebind =
                                targetIdent0 &&
                                (targetType.name ==
                                     "Span" ||
                                 wrappers.count(
                                     targetIdent0
                                         ->name) ||
                                 targetType.viewKind ==
                                     "ref");
                            if (!viewRebind &&
                                targetRoot
                                    .has_value() &&
                                aliases.count(
                                    *targetRoot) &&
                                mayHoldFn(
                                    typeOfExpr(
                                        assign->target
                                            .get())) &&
                                !(ignoreDiagnosed &&
                                  unprovenAliases.count(
                                      *targetRoot))) {
                                return true;
                            }
                            if (walkExpr(
                                    assign->value
                                        .get())) {
                                return true;
                            }
                            if (targetIdent0) {
                                noteDerivedBinding(
                                    targetIdent0->name,
                                    assign->value
                                        .get());
                            }
                            return false;
                        }
                        if (const auto* bind =
                                dynamic_cast<
                                    const BindingStmt*>(
                                    stmt)) {
                            if (bind->value &&
                                walkExpr(
                                    bind->value.get())) {
                                return true;
                            }
                            // Alias of the parameter
                            // place: later assigns
                            // through it count.
                            if (bind->value) {
                                const Expr* place =
                                    bind->value.get();
                                if (const auto* borrow =
                                        dynamic_cast<
                                            const BorrowExpr*>(
                                            place)) {
                                    place = borrow->target
                                                .get();
                                }
                                const auto placeRoot =
                                    rootNameOf(place);
                                if (placeRoot
                                        .has_value() &&
                                    aliases.count(
                                        *placeRoot) &&
                                    (dynamic_cast<
                                         const BorrowExpr*>(
                                         bind->value
                                             .get()) ||
                                     typeOfExpr(
                                             bind->value
                                                 .get())
                                             .viewKind ==
                                         "ref mut")) {
                                    aliases.insert(
                                        bind->name);
                                }
                                noteDerivedBinding(
                                    bind->name,
                                    bind->value.get());
                            }
                            return false;
                        }
                        if (const auto* exprStmt =
                                dynamic_cast<
                                    const ExprStmt*>(
                                    stmt)) {
                            return walkExpr(
                                exprStmt->expr.get());
                        }
                        if (const auto* ret =
                                dynamic_cast<
                                    const ReturnStmt*>(
                                    stmt)) {
                            return walkExpr(
                                ret->value.get());
                        }
                        if (const auto* ifStmt =
                                dynamic_cast<
                                    const IfStmt*>(
                                    stmt)) {
                            return walkExpr(
                                       ifStmt->condition
                                           .get()) ||
                                walkStmt(
                                    ifStmt->thenBlock
                                        .get()) ||
                                walkStmt(
                                    ifStmt->elseBlock
                                        .get());
                        }
                        if (const auto* loop =
                                dynamic_cast<
                                    const LoopStmt*>(
                                    stmt)) {
                            return walkExpr(
                                       loop->condition
                                           .get()) ||
                                walkStmt(
                                    loop->body.get());
                        }
                        if (const auto* scan =
                                dynamic_cast<
                                    const ScanStmt*>(
                                    stmt)) {
                            if (walkExpr(
                                    scan->iterable
                                        .get())) {
                                return true;
                            }
                            const auto savedAliases =
                                aliases;
                                const auto savedUnproven =
                                    unprovenAliases;
                            const auto savedWrappers =
                                wrappers;
                            const auto savedClosures =
                                closureViewFns;
                            const bool itemAlias =
                                derivedView(
                                    scan->iterable
                                        .get());
                            aliases.erase(
                                scan->itemName);
                            wrappers.erase(
                                scan->itemName);
                            closureViewFns.erase(
                                scan->itemName);
                            unprovenAliases.erase(
                                scan->itemName);
                            if (!scan->indexName
                                     .empty()) {
                                aliases.erase(
                                    scan->indexName);
                                wrappers.erase(
                                    scan->indexName);
                                closureViewFns.erase(
                                    scan->indexName);
                            }
                            if (itemAlias) {
                                aliases.insert(
                                    scan->itemName);
                                if (rootUnproven(
                                        scan->iterable
                                            .get())) {
                                    unprovenAliases
                                        .insert(
                                            scan
                                                ->itemName);
                                }
                            }
                            const bool drops = walkStmt(
                                scan->body.get());
                            aliases = savedAliases;
                                unprovenAliases =
                                    savedUnproven;
                            wrappers = savedWrappers;
                            closureViewFns =
                                savedClosures;
                            return drops;
                        }
                        if (const auto* scope =
                                dynamic_cast<
                                    const ScopeStmt*>(
                                    stmt)) {
                            return walkStmt(
                                scope->body.get());
                        }
                        if (const auto* pick =
                                dynamic_cast<
                                    const PickStmt*>(
                                    stmt)) {
                            if (walkExpr(
                                    pick->value.get())) {
                                return true;
                            }
                            const bool slotPayload =
                                derivedView(
                                    pick->value.get());
                            for (const auto& branch :
                                 pick->branches) {
                                const auto savedAliases =
                                    aliases;
                                    const auto savedUnproven =
                                        unprovenAliases;
                                const auto savedWrappers =
                                    wrappers;
                                const auto
                                    savedClosures =
                                        closureViewFns;
                                for (const auto& name :
                                     branch.bindings) {
                                    aliases.erase(name);
                                    wrappers.erase(name);
                                    closureViewFns
                                        .erase(name);
                                    unprovenAliases
                                        .erase(name);
                                    if (slotPayload) {
                                        aliases.insert(
                                            name);
                                        if (rootUnproven(
                                                pick->value
                                                    .get())) {
                                            unprovenAliases
                                                .insert(
                                                    name);
                                        }
                                    }
                                }
                                const bool drops =
                                    walkStmt(
                                        branch.body
                                            .get());
                                aliases = savedAliases;
                                unprovenAliases =
                                    savedUnproven;
                                wrappers =
                                    savedWrappers;
                                closureViewFns =
                                    savedClosures;
                                if (drops) {
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (const auto* tryStmt =
                                dynamic_cast<
                                    const TryStmt*>(
                                    stmt)) {
                            if (walkExpr(
                                    tryStmt->expr
                                        .get()) ||
                                walkStmt(
                                    tryStmt->failBlock
                                        .get())) {
                                return true;
                            }
                            if (!tryStmt->name
                                     .empty()) {
                                const bool derived =
                                    derivedView(
                                        tryStmt->expr
                                            .get());
                                aliases.erase(
                                    tryStmt->name);
                                wrappers.erase(
                                    tryStmt->name);
                                closureViewFns.erase(
                                    tryStmt->name);
                                unprovenAliases.erase(
                                    tryStmt->name);
                                if (derived) {
                                    aliases.insert(
                                        tryStmt->name);
                                    if (rootUnproven(
                                            tryStmt->expr
                                                .get())) {
                                        unprovenAliases
                                            .insert(
                                                tryStmt
                                                    ->name);
                                    }
                                }
                            }
                            return false;
                        }
                        if (const auto* raw =
                                dynamic_cast<
                                    const RawStmt*>(
                                    stmt)) {
                            return walkStmt(
                                raw->body.get());
                        }
                        return false;
                    };
                    return walkStmt(fn->body.get());
                };
                for (size_t i = 0; i < inputs.size();
                     ++i) {
                    Expr* input = inputs[i];
                    const auto* borrow =
                        dynamic_cast<const BorrowExpr*>(
                            input);
                    const bool mutableHand =
                        (borrow && borrow->isMutable) ||
                        typeOfExpr(input).viewKind ==
                            "ref mut";
                    if (!mutableHand) {
                        continue;
                    }
                    const Expr* place =
                        borrow ? borrow->target.get()
                               : input;
                    const auto placeRoot =
                        rootNameOf(place);
                    if (!placeRoot.has_value()) {
                        continue;
                    }
                    const auto rootIt =
                        varStates.find(*placeRoot);
                    if (rootIt == varStates.end()) {
                        continue;
                    }
                    bool guarded = false;
                    std::set<size_t> guardIds;
                    const auto noteState =
                        [&](const TrackedVar& state) {
                            for (const BorrowToken&
                                     active :
                                 state.activeBorrows) {
                                if (active
                                        .storedElementGuard) {
                                    guarded = true;
                                    guardIds.insert(
                                        active
                                            .borrowId);
                                }
                            }
                        };
                    noteState(rootIt->second);
                    if (const auto* rootIdent =
                            dynamic_cast<
                                const IdentExpr*>(
                                place)) {
                        for (const auto& [key, name,
                                          placePath] :
                             successorUltimatePlaces(
                                 rootIdent)) {
                            (void)key;
                            (void)placePath;
                            const auto ultimate =
                                varStates.find(name);
                            if (ultimate !=
                                varStates.end()) {
                                noteState(
                                    ultimate->second);
                            }
                        }
                    } else {
                        // Place rooted at a carrier
                        // binding (`ref mut g` is an
                        // ident; `ref mut g.fs` was
                        // already judged by the
                        // argument borrow itself):
                        // judge the ultimates of the
                        // root binding.
                        IdentExpr rootProbe;
                        rootProbe.name = *placeRoot;
                        for (const auto& [key, name,
                                          placePath] :
                             successorUltimatePlaces(
                                 &rootProbe)) {
                            (void)key;
                            (void)placePath;
                            const auto ultimate =
                                varStates.find(name);
                            if (ultimate !=
                                varStates.end()) {
                                noteState(
                                    ultimate->second);
                            }
                        }
                    }
                    if (!guarded) {
                        continue;
                    }
                    // A proven extraction or
                    // insert/replace helper whose
                    // handed-back result is kept
                    // intact (`val gone =
                    // take_pop(ref mut bags)`, `val
                    // old = stash_insert(bag, ref
                    // mut table)`) drops nothing: the
                    // guard clones onto the keeping
                    // place exactly as the direct
                    // bound form, so this call is not
                    // the dropping mutation judged
                    // here. A discard or consuming
                    // result keeps the report
                    // (integrasi60 residual).
                    {
                        const auto boundTarget =
                            boundStoreTargets.find(
                                call);
                        const bool keeping =
                            boundTarget !=
                                boundStoreTargets
                                    .end() &&
                            boundTarget->second != "_";
                        {
                            FnDecl* mutableDecl =
                                declIt->second;
                            const auto extraction =
                                proveHelperExtraction(
                                    mutableDecl);
                            if (extraction
                                    .has_value() &&
                                helperProofPreconditionsHold(
                                    *extraction,
                                    inputs, call) &&
                                extraction
                                        ->targetParam ==
                                    i &&
                                (keeping ||
                                 extraction
                                     ->paramPlaceParam
                                     .has_value())) {
                                continue;
                            }
                            bool provenBound = false;
                            for (size_t v = 0;
                                 v < inputs.size();
                                 ++v) {
                                const auto proof =
                                    proveHelperStore(
                                        mutableDecl, v);
                                provenBound =
                                    provenBound ||
                                    (proof.has_value() &&
                                     helperProofPreconditionsHold(
                                         *proof,
                                         inputs, call) &&
                                     proof->targetParam ==
                                         i &&
                                     ((keeping &&
                                       proof
                                           ->handBackOld) ||
                                      proof
                                          ->paramPlaceParam
                                          .has_value()));
                            }
                            if (provenBound) {
                                continue;
                            }
                        }
                    }
                    std::set<std::string> visited;
                    if (!bodyMayDrop(
                            decl, decl->params[i].name,
                            visited, false)) {
                        // The body provably drops no
                        // element derived from this
                        // guarded place (a disjoint
                        // shadow/rebind assign, a
                        // header read): handing it
                        // `ref mut` is exact, so the
                        // argument borrow is exempt
                        // from exactly these guards
                        // (integrasi62 residual).
                        for (const auto& [name,
                                          state] :
                             varStates) {
                            (void)name;
                            for (const BorrowToken&
                                     active :
                                 state
                                     .activeBorrows) {
                                if (active
                                        .storedElementGuard &&
                                    active.rootName ==
                                        *placeRoot) {
                                    guardIds.insert(
                                        active
                                            .borrowId);
                                }
                            }
                        }
                        auto& recorded =
                            ownershipResult
                                .provenHelperNoDropInputs
                                    [call];
                        if (std::find(
                                recorded.begin(),
                                recorded.end(),
                                i) == recorded.end()) {
                            recorded.push_back(i);
                        }
                        for (const size_t guardId :
                             guardIds) {
                            siblingStoreGuardExemptions
                                .insert({input,
                                         guardId});
                            siblingStoreGuardExemptions
                                .insert({place,
                                         guardId});
                            siblingStoreGuardExemptions
                                .insert({call,
                                         guardId});
                        }
                    } else {
                        // A forwarded plain
                        // `Maybe[Span[T]]` wrapper
                        // assigned through in the
                        // helper is already rejected
                        // in that body as not proven
                        // unique (integrasi63
                        // residual): when every
                        // dropping operation is that
                        // diagnosed assign, this call
                        // does not restate it. Any
                        // other dropping operation
                        // still reports here.
                        std::set<std::string>
                            visitedDiagnosed;
                        if (!bodyMayDrop(
                                decl,
                                decl->params[i].name,
                                visitedDiagnosed,
                                true)) {
                            provParamReportedConflicts
                                .insert(
                                    {call,
                                     *placeRoot});
                            break;
                        }
                        // The same guarded element
                        // already reported at its
                        // container reassign or
                        // keeping-place drop is one
                        // danger (integrasi69
                        // residual).
                        const auto rootState =
                            varStates.find(*placeRoot);
                        if (rootState ==
                                varStates.end() ||
                            claimStoredGuardReport(
                                rootState->second)) {
                            reportError(
                                call,
                                "Cannot mutate `" +
                                    *placeRoot +
                                    "` through this call "
                                    "while a closure that "
                                    "borrows a stored element "
                                    "is still alive. Hint: "
                                    "finish using the closure "
                                    "first, or mutate a "
                                    "disjoint place directly.");
                        }
                        break;
                    }
                }
            }
        } else if (helperSig &&
                   !(helperMethod.has_value() &&
                     helperMethod->isBuiltin)) {
            // No body to prove (an imported `share`
            // helper): a generic parameter spelling
            // (`ref mut Vec[T]`) evaded the argument
            // borrow conflict the plain spelling
            // takes, so handing it a place an
            // intermediate store froze passed check
            // while the imported body dropped the
            // element (integrasi58 audit). The
            // plain spelling already conflicts at
            // the argument, so only the generic
            // spelling reports here, exactly once;
            // growth into a frozen place through an
            // imported helper was already
            // conservative the same way.
            const std::function<bool(
                const ResolvedType&)>
                hasGeneric =
                    [&](const ResolvedType& t) {
                if (t.isGeneric) {
                    return true;
                }
                for (const ResolvedType& param :
                     t.params) {
                    if (hasGeneric(param)) {
                        return true;
                    }
                }
                return false;
            };
            const size_t offset =
                helperMethod.has_value() &&
                        helperSig->paramTypes.size() ==
                            call->args.size() + 1
                    ? 1
                    : 0;
            for (size_t i = 0;
                 i < call->args.size(); ++i) {
                if (i + offset >=
                        helperSig->paramTypes.size() ||
                    !hasGeneric(
                        helperSig
                            ->paramTypes[i + offset])) {
                    continue;
                }
                Expr* input = call->args[i].get();
                const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(
                        input);
                if (!borrow || !borrow->isMutable) {
                    continue;
                }
                const Expr* place =
                    borrow->target.get();
                while (place &&
                       !dynamic_cast<
                           const IdentExpr*>(place)) {
                    if (const auto* member =
                            dynamic_cast<
                                const MemberExpr*>(
                                place)) {
                        place = member->object.get();
                    } else if (const auto* index =
                                   dynamic_cast<
                                       const IndexExpr*>(
                                       place)) {
                        place = index->object.get();
                    } else {
                        place = nullptr;
                    }
                }
                const auto* rootIdent =
                    dynamic_cast<const IdentExpr*>(
                        place);
                if (!rootIdent) {
                    continue;
                }
                const auto rootIt =
                    varStates.find(rootIdent->name);
                if (rootIt == varStates.end()) {
                    continue;
                }
                bool guarded = false;
                for (const BorrowToken& active :
                     rootIt->second.activeBorrows) {
                    guarded = guarded ||
                        active.storedElementGuard;
                }
                if (guarded &&
                    claimStoredGuardReport(
                        rootIt->second)) {
                    reportError(
                        call,
                        "Cannot mutate `" +
                            rootIdent->name +
                            "` through this call "
                            "while a closure that "
                            "borrows a stored element "
                            "is still alive. Hint: "
                            "finish using the closure "
                            "first, or mutate a "
                            "disjoint place directly.");
                    break;
                }
            }
        }
    }
}

} // namespace claw::frontend
