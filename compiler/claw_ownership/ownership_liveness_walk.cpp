// Expression/statement walk recording carrier use, kill,
// and exit events (see ownership_liveness.cpp).

#include "claw_ownership/ownership_internal.h"
#include "claw_ownership/ownership_liveness_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/range_literal.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <string_view>

namespace claw::frontend {

using namespace ownership_detail;

namespace ownership_detail {


// A store successor place whose ultimate container is
// tracked in this frame: an owned place, or a place
// through a known `ref mut` alias of one.
bool LastUseWalker::isTrackedSuccessorPlace(const Expr* node) const {
    if (isOwnedPlace(node)) {
        return true;
    }
    const IdentExpr* root = placeRootIdent(node);
    if (!root) {
        return false;
    }
    const auto found = aliasByName.find(root->name);
    return found != aliasByName.end() &&
           !found->second.unknown &&
           !found->second.rootKeys.empty();
}


void LastUseWalker::placeRootAllowed(const Expr* node) {
    if (isTrackedSuccessorPlace(node)) {
        exprRootAllowed(node);
    } else {
        expr(node);
    }
}


// A type that may hold a closure: fn-deep through
// shapes/choices, or a generic/unknown type that may
// instantiate as one.
bool LastUseWalker::mayContainFnDeep(const ResolvedType& type) const {
    if (type.isGeneric || type.isUnknown()) {
        return true;
    }
    for (const ResolvedType& param : type.params) {
        if (mayContainFnDeep(param)) {
            return true;
        }
    }
    return containsFnDeep(type);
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
void LastUseWalker::scrutineeValue(const Expr* node) {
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


void LastUseWalker::adoptedValue(const Expr* node) {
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
    } else if (dynamic_cast<const BorrowExpr*>(node)) {
        // `val r = ref fs` / `r = ref mut bag.fs`: the
        // alias binding adopts a clone of the
        // container's capture guards
        // (adoptClosureValue), so the container does
        // not escape untracked and its guard ends at
        // this last use while the clone guards the
        // source until the alias's last use -- exactly
        // like a Span alias. A parameter root has no
        // local binding key and no guard this frame may
        // release, so it stays an ordinary escaping
        // use and the caller's container stays frozen
        // for the whole call.
        const IdentExpr* root = placeRootIdent(node);
        if (root && !root->backendBindingKey.empty()) {
            exprRootAllowed(node);
        } else {
            expr(node);
        }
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
                         withUnknownAliases(
                             branch.bindings, [&] {
                                 altBranchAdopted(
                                     pick,
                                     branch.body.get());
                             });
                     }
                 });
    } else {
        expr(node);
    }
}


void LastUseWalker::expr(const Expr* node) {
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
        // it. A closure passed as an argument to a named
        // function or method whose result holds no closure
        // (`apply(mul, 14)`, `fs.push(mul)`,
        // `arena.alloc(mul)`) likewise ends with the call:
        // storing it clones its guard onto the receiver or
        // `ref mut` target (see argCannotEscape below). A
        // result holding a closure may be the argument
        // itself, so those escape unless a binding adopts
        // the result (callArgUseAllowed, set by
        // adoptedValue).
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
                const bool metadata =
                    methodSignature->isBuiltin &&
                    call->args.empty() &&
                    (member->member == "len" || member->member == "chars_count" ||
                     member->member == "is_empty" ||
                     member->member == "capacity");
                const bool savedMetadata = metadataUse;
                metadataUse = metadata;
                placeRootAllowed(member->object.get());
                metadataUse = savedMetadata;
            } else {
                expr(member->object.get());
            }
        } else if (const auto* member =
                       dynamic_cast<const MemberExpr*>(
                           call->callee.get())) {
            // A callee member here is a method name,
            // not a field projection: the receiver is
            // a whole-root use for path purposes.
            withClearedProjection([&] {
                exprPlaceObject(member->object.get());
            });
        } else {
            expr(call->callee.get());
        }
        const ResolvedType* resultType =
            semantic ? semantic->lookupExprType(node) : nullptr;
        const FunctionSignature* callSignature =
            methodSignature.has_value()
                ? &methodSignature->function
                : (semantic ? semantic->lookupCallableSignature(
                                  call->callee.get())
                            : nullptr);
        const bool namedCallee =
            callSignature != nullptr &&
            !callSignature->externalInfo.has_value();
        // A closure/container argument handed to a named
        // function or method whose result holds no
        // closure cannot escape untracked, even beside a
        // `ref mut` argument it could be stored through
        // (`apply(f, ref mut out)`, `stash(f, ref mut
        // box)`), when every place it could be stored
        // into is a tracked local owned place: a proven
        // store effect tags the stored closure's guard
        // with the target root, an unproven summary
        // adopts conservatively onto every such target,
        // and the provenance-parameter check owns any
        // mutation of the captured owner inside the
        // callee. The argument's own guard therefore
        // ends at this last use while a clone guards
        // any successor. A successor rooted at a
        // parameter or through an untracked alias
        // (`box.push(f)` over a parameter `box`,
        // `stash(f, box)` forwarding a parameter place)
        // adopts no clone this frame can release, so
        // the argument stays escaping and its guard
        // freezes the source for the rest of the frame
        // -- the caller may call the stored closure
        // after this frame changes the owner. A closure
        // or foreign callee has no summary either, so
        // its arguments stay escaping.
        bool successorsTracked = true;
        if (methodSignature.has_value()) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        call->callee.get())) {
                const ResolvedType* receiverType =
                    semantic ? semantic->lookupExprType(
                                   member->object.get())
                             : nullptr;
                if (!receiverType ||
                    (mayContainFnDeep(*receiverType) &&
                     !isTrackedSuccessorPlace(member->object.get()))) {
                    successorsTracked = false;
                }
            }
        }
        for (const auto& arg : call->args) {
            const ResolvedType* argType =
                semantic ? semantic->lookupExprType(arg.get())
                         : nullptr;
            if (argType && argType->viewKind == "ref mut" &&
                mayContainFnDeep(*argType) &&
                !isTrackedSuccessorPlace(arg.get())) {
                successorsTracked = false;
            }
        }
        const bool argCannotEscape =
            callArgUseAllowed ||
            (namedCallee && successorsTracked && resultType &&
             !ownership_detail::typeContainsFn(*resultType));
        // A `ref`/`ref mut` fn-container place handed to
        // a named function or method (`call_first(ref
        // fs)`, `stash(ref text, ref mut box)`,
        // `extract(ref mut box, ref mut out)`) does not
        // let the container escape untracked, by the
        // same store-effect/adoption argument: a closure
        // extracted into another place clones its guard
        // there, and a returned closure's provenance
        // binds the receiving binding. The source
        // therefore freezes exactly while the container
        // (or a clone-guarded successor) may still be
        // called, and releases at its last use.
        // A closure literal with recorded return
        // sources (`val id = |x: ref mut Vec[fn]| x`)
        // is the same tracked hand-off as a named
        // callee: its single-tail body can only alias
        // the argument place into the result, whose
        // receiving binding adopts the guard clone.
        bool recordedClosureCallee = false;
        if (const auto* calleeIdent =
                dynamic_cast<const IdentExpr*>(
                    call->callee.get())) {
            const auto found =
                closureReturnSourcesByName.find(
                    calleeIdent->name);
            recordedClosureCallee =
                found !=
                    closureReturnSourcesByName.end() &&
                !found->second.unknown &&
                !found->second.sources.empty();
        }
        for (const auto& arg : call->args) {
            const ResolvedType* argType =
                semantic ? semantic->lookupExprType(arg.get())
                         : nullptr;
            if ((namedCallee || recordedClosureCallee) &&
                argType &&
                (argType->viewKind == "ref" ||
                 argType->viewKind == "ref mut") &&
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
        // Reading a plain field (`tuple.1`, a scalar
        // shape field) copies plain data out: it
        // cannot keep the carrier aggregate or any
        // closure inside it, so the root use does
        // not escape and the carrier guard ends at
        // this last use. A view/carrier/Fn-deep
        // field read stays ordinary.
        const ResolvedType* fieldType =
            semantic ? semantic->lookupExprType(node)
                     : nullptr;
        if (fieldType && !fieldType->isView() &&
            !ownership_detail::isBorrowCarrierType(
                *fieldType) &&
            !containsFnDeep(*fieldType)) {
            exprRootAllowed(member);
        } else {
            withProjection(member->member, [&] {
                exprPlaceObject(member->object.get());
            });
        }
    } else if (const auto* index = dynamic_cast<const IndexExpr*>(node)) {
        withProjection("[]", [&] {
            exprPlaceObject(index->object.get());
        });
        withClearedProjection(
            [&] { expr(index->index.get()); });
    } else if (const auto* borrow = dynamic_cast<const BorrowExpr*>(node)) {
        exprPlaceObject(borrow->target.get());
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
        std::vector<std::string> paramNames;
        for (const ClosureParam& param : closure->params) {
            paramNames.push_back(param.name);
        }
        withUnknownAliases(paramNames, [&] {
            inContext(closure, info, [&] {
                withClearedProjection([&] {
                    expr(closure->bodyExpr.get());
                    block(closure->bodyBlock.get());
                });
            });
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
                withUnknownAliases(branch.bindings, [&] {
                    altBranch(pick, branch.body.get());
                });
            }
        });
    }
    // Literals carry no identifier use. Every other Expr
    // subclass above is enumerated; a new subclass must be
    // added here or its uses would be invisible to release.
}


void LastUseWalker::block(const BlockStmt* node) {
    if (!node) {
        return;
    }
    for (const auto& statement : node->statements) {
        stmt(statement.get());
    }
}


void LastUseWalker::stmt(const Stmt* node) {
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
            const AliasInfo aliasInfo =
                aliasInfoOfValue(assign->value.get());
            adoptedValue(assign->value.get());
            const auto* target =
                dynamic_cast<const IdentExpr*>(assign->target.get());
            recordAlias(target->name, aliasInfo);
            recordClosureReturnSources(
                target->name, assign->value.get());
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
                // A whole-field replacement
                // (`self.fs = vec[]`, `h.inner.fs =
                // ...`) drops every closure stored
                // under that field, so it kills a
                // self-store guard on a slot inside
                // it exactly as a binding rebind
                // kills the whole root. An index
                // target (`fs[0] = ...`) replaces
                // one element only; sibling elements
                // may still hold the guarded
                // closure, so it kills nothing.
                if (assign->op == "=") {
                    std::vector<std::string> path;
                    const Expr* place =
                        assign->target.get();
                    while (const auto* member =
                               dynamic_cast<
                                   const MemberExpr*>(
                                   place)) {
                        path.insert(path.begin(),
                                    member->member);
                        place = member->object.get();
                    }
                    if (const auto* root =
                            dynamic_cast<
                                const IdentExpr*>(
                                place);
                        root && !path.empty()) {
                        noteKill(
                            root->name,
                            root->backendBindingKey,
                            std::move(path));
                    }
                }
            } else {
                expr(assign->target.get());
            }
        }
    } else if (const auto* binding = dynamic_cast<const BindingStmt*>(node)) {
        const AliasInfo aliasInfo =
            aliasInfoOfValue(binding->value.get());
        adoptedValue(binding->value.get());
        if (binding->tuplePattern) {
            const std::function<void(const PickPattern*)>
                markUnknown = [&](const PickPattern* pattern) {
                    if (!pattern) {
                        return;
                    }
                    if (pattern->kind ==
                        PickPatternKind::Binding) {
                        recordUnknownAlias(pattern->name);
                    }
                    for (const auto& element :
                         pattern->elements) {
                        markUnknown(element.get());
                    }
                };
            markUnknown(binding->tuplePattern.get());
        } else {
            recordAlias(binding->name, aliasInfo);
            recordClosureReturnSources(
                binding->name, binding->value.get());
        }
        if (semantic && !binding->tuplePattern) {
            const auto typeIt =
                semantic->result().bindingTypes.find(binding);
            if (typeIt != semantic->result().bindingTypes.end()) {
                noteDefine(binding->name, binding->backendBindingKey,
                           &typeIt->second);
            }
        }
    } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(node)) {
        // The unwrapped payload aliases exactly what
        // the scrutinee value aliases (`try
        // m.get_mut(ref k)` binds a `ref mut` place
        // into `m`), so a successor store through it
        // is tracked like the direct place.
        const AliasInfo aliasInfo =
            aliasInfoOfValue(tryStmt->expr.get());
        scrutineeValue(tryStmt->expr.get());
        recordAlias(tryStmt->name, aliasInfo);
        if (tryStmt->failBlock) {
            CarrierContextInfo info;
            info.kind = CarrierContextKind::TryFail;
            withUnknownAliases({tryStmt->failName}, [&] {
                inContext(tryStmt->failBlock.get(), info,
                          [&] {
                              block(tryStmt->failBlock.get());
                          });
            });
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
        withUnknownAliases(
            {scan->itemName, scan->indexName}, [&] {
                inContext(scan->body.get(), info, [&] {
                    if (semantic) {
                        const auto typeIt = semantic->result()
                                                .scanItemTypes
                                                .find(scan);
                        if (typeIt !=
                            semantic->result()
                                .scanItemTypes.end()) {
                            noteDefine(
                                scan->itemName,
                                scan->itemBindingKey,
                                &typeIt->second);
                        }
                    }
                    block(scan->body.get());
                });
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
                withUnknownAliases(branch.bindings, [&] {
                    altBranch(pick, branch.body.get());
                });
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

} // namespace ownership_detail

} // namespace claw::frontend
