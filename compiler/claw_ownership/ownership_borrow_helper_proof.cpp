#include "claw_ownership/ownership_borrow_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <limits>

// Helper-store proof helpers (integrasi59 residual
// split from ownership_borrow_sibling_transfers.cpp
// to keep both files modular): the no-guard keeping
// store exemption and the harmless-expression /
// header-read grammar the returning-helper proof
// reads.
namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::recordNoGuardStoreExemptions(
    const Expr* call, Expr* arg,
    const IdentExpr* containerRoot,
    bool literalKeeping) {
    if (!call || !arg || !containerRoot) {
        return;
    }
    const auto containerIt =
        varStates.find(containerRoot->name);
    if (containerIt == varStates.end() ||
        containerIt->second.bindingIdentity.empty() ||
        containerIt->second.isStaticBorrow) {
        return;
    }
    const std::function<void(Expr*)> collect =
        [&](Expr* node) {
            if (!node) {
                return;
            }
            if (auto* ident =
                    dynamic_cast<IdentExpr*>(node)) {
                if (ident->name == containerRoot->name) {
                    return;
                }
                const auto elementIt =
                    varStates.find(ident->name);
                if (elementIt == varStates.end() ||
                    !elementIt->second.activeBorrows
                         .empty() ||
                    elementIt->second.bindingIdentity
                        .empty() ||
                    !elementIt->second.type->viewKind
                         .empty() ||
                    (elementIt->second.type->name !=
                         "Fn" &&
                     !elementIt->second.type->isGeneric)) {
                    return;
                }
                storedSiblingExemptions.insert(
                    {call,
                     elementIt->second.bindingIdentity,
                     containerIt->second
                         .bindingIdentity});
                return;
            }
            if (auto* closure =
                    dynamic_cast<ClosureExpr*>(node)) {
                // A maker literal handed straight to a
                // proven keeping store (`stash_maker(
                // move || make_show(ref text), ref mut
                // makers)`, `makers.push(move ||
                // ...)`, integrasi61 residual): its
                // move captures travel into the
                // container with the environment, so
                // the provenance pair check's self-alias
                // (the capture owner as both source and
                // changed place) is decided exactly as
                // the bound maker's keeping store is.
                // A discard/consuming try_push result
                // is not keeping: the literal may hand
                // back and drop, so no exemption is
                // recorded and the alias conflicts
                // exactly once. A borrow-capture
                // literal never stores (CAT0114).
                if (!literalKeeping ||
                    !closure->isMove) {
                    return;
                }
                for (const ClosureCapture& capture :
                     closure->captures) {
                    const auto captureIt =
                        varStates.find(capture.name);
                    if (captureIt == varStates.end() ||
                        captureIt->second
                            .bindingIdentity.empty() ||
                        capture.name ==
                            containerRoot->name) {
                        continue;
                    }
                    storedSiblingExemptions.insert(
                        {call,
                         captureIt->second
                             .bindingIdentity,
                         containerIt->second
                             .bindingIdentity});
                }
                return;
            }
            if (auto* array =
                    dynamic_cast<ArrayExpr*>(node)) {
                for (size_t i = 0;
                     i < array->elements.size(); ++i) {
                    if (array->isMap && i % 2 == 0) {
                        continue;
                    }
                    collect(array->elements[i].get());
                }
                return;
            }
            if (auto* shape =
                    dynamic_cast<ShapeInitExpr*>(node)) {
                for (auto& field : shape->fields) {
                    collect(field.value.get());
                }
                return;
            }
            if (auto* tuple =
                    dynamic_cast<TupleExpr*>(node)) {
                for (auto& element : tuple->elements) {
                    collect(element.get());
                }
                return;
            }
            if (auto* innerCall =
                    dynamic_cast<CallExpr*>(node)) {
                // A bound-result store nested in the
                // argument is a leaf: its own keeping
                // registration records its exemption
                // when it is checked.
                const auto method =
                    resolveMethodSignature(
                        innerCall->callee.get());
                if (method.has_value() &&
                    method->isBuiltin &&
                    (method->name == "try_push" ||
                     method->name == "insert" ||
                     method->name == "replace")) {
                    return;
                }
                const auto* calleeIdent =
                    dynamic_cast<const IdentExpr*>(
                        innerCall->callee.get());
                const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        innerCall->callee.get());
                const bool wrapperCall =
                    innerCall->args.size() == 1 &&
                    ((calleeIdent &&
                      (calleeIdent->name == "Some" ||
                       calleeIdent->name == "Ok" ||
                       calleeIdent->name == "Err")) ||
                     (member && member->member == "new" &&
                      typeOfExpr(node).name ==
                          "Anchor"));
                if (wrapperCall) {
                    collect(
                        innerCall->args.front().get());
                }
                return;
            }
            const auto collectBranchTail =
                [&](const BlockStmt* block) {
                    if (!block ||
                        block->statements.empty()) {
                        return;
                    }
                    if (auto* tail =
                            dynamic_cast<ExprStmt*>(
                                block->statements.back()
                                    .get())) {
                        collect(tail->expr.get());
                    }
                };
            if (auto* ifExpr =
                    dynamic_cast<IfExpr*>(node)) {
                collectBranchTail(
                    ifExpr->thenBlock.get());
                collectBranchTail(
                    ifExpr->elseBlock.get());
                return;
            }
            if (auto* pickExpr =
                    dynamic_cast<PickExpr*>(node)) {
                for (auto& branch :
                     pickExpr->branches) {
                    collectBranchTail(
                        branch.body.get());
                }
                return;
            }
        };
    collect(arg);
}

namespace ownership_detail {

bool exprMentionsName(const Expr* expr,
                      const std::string& name);

namespace {

// Does this statement mention `name`? A binding or
// pattern that shadows `name` counts as a mention:
// later mentions would be ambiguous, so the proof
// never guesses which binding they name.
bool stmtMentionsName(const Stmt* stmt,
                      const std::string& name) {
    if (!stmt) {
        return false;
    }
    if (const auto* exprStmt =
            dynamic_cast<const ExprStmt*>(stmt)) {
        return exprMentionsName(exprStmt->expr.get(),
                                name);
    }
    if (const auto* bind =
            dynamic_cast<const BindingStmt*>(stmt)) {
        return bind->name == name ||
            bind->tuplePattern != nullptr ||
            exprMentionsName(bind->value.get(), name);
    }
    if (const auto* ret =
            dynamic_cast<const ReturnStmt*>(stmt)) {
        return exprMentionsName(ret->value.get(), name);
    }
    if (const auto* assign =
            dynamic_cast<const AssignStmt*>(stmt)) {
        return exprMentionsName(assign->target.get(),
                                name) ||
            exprMentionsName(assign->value.get(), name);
    }
    if (const auto* block =
            dynamic_cast<const BlockStmt*>(stmt)) {
        for (const auto& inner : block->statements) {
            if (stmtMentionsName(inner.get(), name)) {
                return true;
            }
        }
        return false;
    }
    if (const auto* ifStmt =
            dynamic_cast<const IfStmt*>(stmt)) {
        return exprMentionsName(ifStmt->condition.get(),
                                name) ||
            stmtMentionsName(ifStmt->thenBlock.get(),
                             name) ||
            stmtMentionsName(ifStmt->elseBlock.get(),
                             name);
    }
    if (const auto* pick =
            dynamic_cast<const PickStmt*>(stmt)) {
        if (exprMentionsName(pick->value.get(), name)) {
            return true;
        }
        for (const PickBranch& branch : pick->branches) {
            for (const std::string& binding :
                 branch.bindings) {
                if (binding == name) {
                    return true;
                }
            }
            if (stmtMentionsName(branch.body.get(),
                                 name)) {
                return true;
            }
        }
        return false;
    }
    // Loops, scans, scopes, try, raw: unlisted
    // statements are treated as mentioning.
    return true;
}

bool blockMentionsName(const BlockStmt* block,
                       const std::string& name) {
    return stmtMentionsName(block, name);
}

} // namespace

// Does this expression mention `name` as a binding
// (closure bodies included: a capture mentions it)?
bool exprMentionsName(const Expr* expr,
                      const std::string& name) {
    if (!expr) {
        return false;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name == name;
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        return exprMentionsName(member->object.get(),
                                name);
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        return exprMentionsName(index->object.get(),
                                name) ||
            exprMentionsName(index->index.get(), name);
    }
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(expr)) {
        return exprMentionsName(borrow->target.get(),
                                name);
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        if (exprMentionsName(call->callee.get(), name)) {
            return true;
        }
        for (const auto& arg : call->args) {
            if (exprMentionsName(arg.get(), name)) {
                return true;
            }
        }
        return false;
    }
    if (const auto* binary =
            dynamic_cast<const BinaryExpr*>(expr)) {
        return exprMentionsName(binary->left.get(),
                                name) ||
            exprMentionsName(binary->right.get(), name);
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr)) {
        return exprMentionsName(unary->operand.get(),
                                name);
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            if (exprMentionsName(element.get(), name)) {
                return true;
            }
        }
        return false;
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            if (exprMentionsName(element.get(), name)) {
                return true;
            }
        }
        return false;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field : shape->fields) {
            if (exprMentionsName(field.value.get(),
                                 name)) {
                return true;
            }
        }
        return false;
    }
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        for (const ClosureCapture& capture :
             closure->captures) {
            if (capture.name == name) {
                return true;
            }
        }
        if (exprMentionsName(closure->bodyExpr.get(),
                             name)) {
            return true;
        }
        if (closure->bodyBlock) {
            for (const auto& stmt :
                 closure->bodyBlock->statements) {
                if (const auto* exprStmt =
                        dynamic_cast<const ExprStmt*>(
                            stmt.get())) {
                    if (exprMentionsName(
                            exprStmt->expr.get(), name)) {
                        return true;
                    }
                } else if (const auto* ret =
                               dynamic_cast<
                                   const ReturnStmt*>(
                                   stmt.get())) {
                    if (exprMentionsName(ret->value.get(),
                                         name)) {
                        return true;
                    }
                } else {
                    return true;
                }
            }
        }
        return false;
    }
    if (const auto* fstring =
            dynamic_cast<const FStringExpr*>(expr)) {
        for (const auto& part : fstring->parts) {
            if (part.expr &&
                exprMentionsName(part.expr.get(), name)) {
                return true;
            }
        }
        return false;
    }
    if (dynamic_cast<const BoolExpr*>(expr) ||
        dynamic_cast<const IntExpr*>(expr) ||
        dynamic_cast<const FloatExpr*>(expr) ||
        dynamic_cast<const CharExpr*>(expr) ||
        dynamic_cast<const StringExpr*>(expr)) {
        // A literal mentions no binding: `return 7`
        // after the store does not mention the stored
        // value (integrasi59 residual: the literal
        // fell through to the mentioning default, so
        // every helper whose body returns a value
        // failed the keeping-store proof where the
        // Unit form was exact).
        return false;
    }
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        // A branch expression mentions exactly what
        // its condition and branch statements mention
        // (integrasi60 residual: the branch store and
        // the branch-tail compute form beside it).
        return exprMentionsName(ifExpr->condition.get(),
                                name) ||
            blockMentionsName(ifExpr->thenBlock.get(),
                              name) ||
            blockMentionsName(ifExpr->elseBlock.get(),
                              name);
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (exprMentionsName(pick->value.get(), name)) {
            return true;
        }
        for (const PickBranch& branch : pick->branches) {
            for (const std::string& binding :
                 branch.bindings) {
                if (binding == name) {
                    return true;
                }
            }
            if (blockMentionsName(branch.body.get(),
                                  name)) {
                return true;
            }
        }
        return false;
    }
    // Anything unlisted: treat as mentioning, never
    // guess a body is clean.
    return true;
}

// Whether evaluating this expression may run user
// code. Conservative: anything unlisted may.
bool exprMayRunCode(const Expr* expr) {
    if (!expr) {
        return false;
    }
    if (dynamic_cast<const CallExpr*>(expr) ||
        dynamic_cast<const BinaryExpr*>(expr)) {
        // A call, and an operator (a user `implements`
        // operator runs a body; a builtin one is
        // indistinguishable here without the checker).
        return true;
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        return exprMayRunCode(member->object.get());
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        return exprMayRunCode(index->object.get()) ||
            exprMayRunCode(index->index.get());
    }
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(expr)) {
        return exprMayRunCode(borrow->target.get());
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr)) {
        return exprMayRunCode(unary->operand.get());
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            if (exprMayRunCode(element.get())) {
                return true;
            }
        }
        return false;
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            if (exprMayRunCode(element.get())) {
                return true;
            }
        }
        return false;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field : shape->fields) {
            if (exprMayRunCode(field.value.get())) {
                return true;
            }
        }
        return false;
    }
    if (dynamic_cast<const ClosureExpr*>(expr) ||
        dynamic_cast<const IdentExpr*>(expr) ||
        dynamic_cast<const BoolExpr*>(expr) ||
        dynamic_cast<const IntExpr*>(expr) ||
        dynamic_cast<const FloatExpr*>(expr) ||
        dynamic_cast<const CharExpr*>(expr) ||
        dynamic_cast<const StringExpr*>(expr)) {
        // A closure literal captures places; its body
        // runs only when called, which is a call node
        // above.
        return false;
    }
    if (const auto* fstring =
            dynamic_cast<const FStringExpr*>(expr)) {
        for (const auto& part : fstring->parts) {
            if (part.expr &&
                exprMayRunCode(part.expr.get())) {
                return true;
            }
        }
        return false;
    }
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        if (exprMayRunCode(ifExpr->condition.get())) {
            return true;
        }
        for (const BlockStmt* branch :
             {ifExpr->thenBlock.get(),
              ifExpr->elseBlock.get()}) {
            if (!branch) {
                continue;
            }
            for (const auto& stmt : branch->statements) {
                const auto* exprStmt =
                    dynamic_cast<const ExprStmt*>(
                        stmt.get());
                const auto* ret =
                    dynamic_cast<const ReturnStmt*>(
                        stmt.get());
                if ((!exprStmt && !ret) ||
                    exprMayRunCode(
                        exprStmt ? exprStmt->expr.get()
                                 : ret->value.get())) {
                    return true;
                }
            }
        }
        return false;
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (exprMayRunCode(pick->value.get())) {
            return true;
        }
        for (const PickBranch& branch : pick->branches) {
            if (!branch.body) {
                return true;
            }
            for (const auto& stmt :
                 branch.body->statements) {
                const auto* exprStmt =
                    dynamic_cast<const ExprStmt*>(
                        stmt.get());
                const auto* ret =
                    dynamic_cast<const ReturnStmt*>(
                        stmt.get());
                if ((!exprStmt && !ret) ||
                    exprMayRunCode(
                        exprStmt ? exprStmt->expr.get()
                                 : ret->value.get())) {
                    return true;
                }
            }
        }
        return false;
    }
    return true;
}

// Place descent to a root ident: the root name and the
// path inside it, or nullopt for a non-place.
std::optional<std::pair<std::string,
                        std::vector<std::string>>>
placeRootAndPath(const Expr* place) {
    std::vector<std::string> path;
    while (place) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(place)) {
            path.insert(path.begin(), member->member);
            place = member->object.get();
        } else if (const auto* index =
                       dynamic_cast<const IndexExpr*>(
                           place)) {
            path.insert(path.begin(), "[]");
            place = index->object.get();
        } else if (const auto* borrow =
                       dynamic_cast<const BorrowExpr*>(
                           place)) {
            place = borrow->target.get();
        } else {
            break;
        }
    }
    const auto* ident =
        dynamic_cast<const IdentExpr*>(place);
    if (!ident) {
        return std::nullopt;
    }
    return std::pair{ident->name, std::move(path)};
}

// A harmless helper-body expression beside the store
// (integrasi59 residual: a helper whose body returns
// a value -- `kept.push(bag); return 7`,
// `return kept.len() as Int32`, `return Some(7)`,
// `return "kept".to_string()`, a bind or assign of
// the same forms): it mentions neither the stored
// value nor any call that could reach the container
// through a capture or an alias parameter, so it
// cannot drop, extract, call, or escape the stored
// element. Literals, other bindings, projections,
// arithmetic/casts, aggregate and wrapper literals
// of harmless parts, a capture-free closure, a
// header read (`len`/`is_empty`/`capacity`) of a
// place other than the value, and `to_string` on a
// text literal are harmless; every other call, a
// branch, a borrow, and an f-string (interpolation
// runs `Show`) keep the conflict. The target scan
// below separately admits the proven target only as
// a header read's receiver.
bool harmlessHelperExpr(const Expr* expr,
                        const std::string& valueName) {
    if (!expr) {
        return false;
    }
    if (dynamic_cast<const BoolExpr*>(expr) ||
        dynamic_cast<const IntExpr*>(expr) ||
        dynamic_cast<const FloatExpr*>(expr) ||
        dynamic_cast<const CharExpr*>(expr) ||
        dynamic_cast<const StringExpr*>(expr)) {
        return true;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name != valueName;
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        return harmlessHelperExpr(member->object.get(),
                                  valueName);
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        return harmlessHelperExpr(index->object.get(),
                                  valueName) &&
            harmlessHelperExpr(index->index.get(),
                               valueName);
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr)) {
        return harmlessHelperExpr(unary->operand.get(),
                                  valueName);
    }
    if (const auto* binary =
            dynamic_cast<const BinaryExpr*>(expr)) {
        return harmlessHelperExpr(binary->left.get(),
                                  valueName) &&
            harmlessHelperExpr(binary->right.get(),
                               valueName);
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            if (!harmlessHelperExpr(element.get(),
                                    valueName)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            if (!harmlessHelperExpr(element.get(),
                                    valueName)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field : shape->fields) {
            if (!harmlessHelperExpr(field.value.get(),
                                    valueName)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        return closure->captures.empty();
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        const auto* calleeIdent =
            dynamic_cast<const IdentExpr*>(
                call->callee.get());
        const auto* member =
            dynamic_cast<const MemberExpr*>(
                call->callee.get());
        // A choice wrapper (`Some(7)`, a user variant
        // constructor) moves its payload and runs no
        // user code; `Anchor.new` allocates the cell.
        const bool wrapper =
            calleeIdent && !calleeIdent->name.empty() &&
            calleeIdent->name.front() >= 'A' &&
            calleeIdent->name.front() <= 'Z';
        const auto* memberObject =
            member ? dynamic_cast<const IdentExpr*>(
                         member->object.get())
                   : nullptr;
        const bool anchorNew =
            member && member->member == "new" &&
            memberObject &&
            memberObject->name == "Anchor" &&
            call->args.size() == 1;
        if (wrapper || anchorNew) {
            for (const auto& arg : call->args) {
                if (!harmlessHelperExpr(arg.get(),
                                        valueName)) {
                    return false;
                }
            }
            return true;
        }
        if (!member) {
            return false;
        }
        if (member->member == "len" || member->member == "chars_count" ||
            member->member == "is_empty" ||
            member->member == "capacity") {
            const auto place =
                placeRootAndPath(member->object.get());
            if (!place.has_value() ||
                place->first == valueName) {
                return false;
            }
            for (const auto& arg : call->args) {
                if (!harmlessHelperExpr(arg.get(),
                                        valueName)) {
                    return false;
                }
            }
            return true;
        }
        if (member->member == "to_string" &&
            call->args.empty() &&
            dynamic_cast<const StringExpr*>(
                member->object.get())) {
            return true;
        }
        return false;
    }
    return false;
}

// The proven target is mentioned only as a header
// read's receiver (`return kept.len() as Int32`,
// `return Some(kept.len() as Int32)`): any other
// mention (a pop, a reset, a hand-off, returning
// the container itself) could drop the stored
// element before the carrier's last use.
bool targetOnlyHeaderRead(
    const Expr* expr, const std::string& targetName,
    const std::vector<std::string>& targetPath) {
    if (!expr) {
        return true;
    }
    // A place mention of the target root at a
    // disjoint field path (`shelf.xs` beside the
    // proven `shelf.bags`, integrasi63 residual)
    // reaches neither the stored element nor its
    // container; an overlapping place mention is
    // the target itself. Index expressions inside
    // the place are judged on their own.
    if (const auto place = placeRootAndPath(expr);
        place.has_value() &&
        place->first == targetName &&
        !dynamic_cast<const CallExpr*>(expr)) {
        const size_t common =
            std::min(place->second.size(),
                     targetPath.size());
        bool overlap = true;
        for (size_t i = 0; i < common; ++i) {
            if (place->second[i] != targetPath[i] &&
                place->second[i] != "[]" &&
                targetPath[i] != "[]") {
                overlap = false;
                break;
            }
        }
        if (overlap) {
            return false;
        }
        const Expr* node = expr;
        while (node) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        node)) {
                node = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(
                               node)) {
                if (!targetOnlyHeaderRead(
                        index->index.get(), targetName,
                        targetPath)) {
                    return false;
                }
                node = index->object.get();
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(
                               node)) {
                node = borrow->target.get();
            } else {
                break;
            }
        }
        return true;
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        const auto* member =
            dynamic_cast<const MemberExpr*>(
                call->callee.get());
        if (member &&
            (member->member == "len" || member->member == "chars_count" ||
             member->member == "is_empty" ||
             member->member == "capacity")) {
            // The receiver may spell the place's
            // full `span()` (`kept.span().len()`,
            // integrasi65 residual).
            const Expr* receiver = member->object.get();
            if (const auto* spanCall =
                    dynamic_cast<const CallExpr*>(
                        receiver)) {
                if (const auto* spanMember =
                        dynamic_cast<const MemberExpr*>(
                            spanCall->callee.get());
                    spanMember &&
                    spanCall->args.empty() &&
                    spanMember->member == "span") {
                    receiver = spanMember->object.get();
                }
            }
            const auto place =
                placeRootAndPath(receiver);
            if (place.has_value() &&
                place->first == targetName) {
                for (const auto& arg : call->args) {
                    if (!targetOnlyHeaderRead(
                            arg.get(), targetName, targetPath)) {
                        return false;
                    }
                }
                return true;
            }
        }
        if (!targetOnlyHeaderRead(call->callee.get(), targetName, targetPath)) {
            return false;
        }
        for (const auto& arg : call->args) {
            // A shared borrow of the target place
            // handed to a side call
            // (`poke(ref kept)`, `view_of(ref
            // kept)`, integrasi65 residual) only
            // reads through the view: it cannot
            // store into, extract from, or drop
            // the container, exactly as a header
            // read cannot. A `ref mut` borrow or
            // a move of the place keeps the
            // conflict.
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(
                        arg.get());
                borrow && !borrow->isMutable) {
                if (const auto place =
                        placeRootAndPath(
                            borrow->target.get());
                    place.has_value() &&
                    place->first == targetName) {
                    continue;
                }
            }
            if (!targetOnlyHeaderRead(arg.get(), targetName, targetPath)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name != targetName;
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        return targetOnlyHeaderRead(member->object.get(), targetName, targetPath);
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        return targetOnlyHeaderRead(index->object.get(), targetName, targetPath) &&
            targetOnlyHeaderRead(index->index.get(), targetName, targetPath);
    }
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(expr)) {
        return targetOnlyHeaderRead(borrow->target.get(), targetName, targetPath);
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr)) {
        return targetOnlyHeaderRead(unary->operand.get(), targetName, targetPath);
    }
    if (const auto* binary =
            dynamic_cast<const BinaryExpr*>(expr)) {
        return targetOnlyHeaderRead(binary->left.get(), targetName, targetPath) &&
            targetOnlyHeaderRead(binary->right.get(), targetName, targetPath);
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            if (!targetOnlyHeaderRead(element.get(), targetName, targetPath)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            if (!targetOnlyHeaderRead(element.get(), targetName, targetPath)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field : shape->fields) {
            if (!targetOnlyHeaderRead(field.value.get(), targetName, targetPath)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        // A closure capturing the target is judged
        // by its body: a header read of the target
        // (`val g = || kept.len()`) drops nothing,
        // any other mention of the target inside
        // the body keeps the conflict. A capture
        // the body never mentions reaches nothing.
        if (closure->bodyExpr) {
            return targetOnlyHeaderRead(
                closure->bodyExpr.get(), targetName, targetPath);
        }
        if (closure->bodyBlock) {
            for (const auto& stmt :
                 closure->bodyBlock->statements) {
                const Expr* stmtExpr = nullptr;
                if (const auto* exprStmt =
                        dynamic_cast<const ExprStmt*>(
                            stmt.get())) {
                    stmtExpr = exprStmt->expr.get();
                } else if (const auto* bind =
                               dynamic_cast<
                                   const BindingStmt*>(
                                   stmt.get())) {
                    if (bind->name == targetName ||
                        bind->tuplePattern) {
                        return false;
                    }
                    stmtExpr = bind->value.get();
                } else if (const auto* ret =
                               dynamic_cast<
                                   const ReturnStmt*>(
                                   stmt.get())) {
                    stmtExpr = ret->value.get();
                } else if (const auto* assign =
                               dynamic_cast<
                                   const AssignStmt*>(
                                   stmt.get())) {
                    if (!targetOnlyHeaderRead(
                            assign->target.get(),
                            targetName, targetPath) ||
                        !targetOnlyHeaderRead(
                            assign->value.get(), targetName, targetPath)) {
                        return false;
                    }
                    continue;
                } else {
                    return false;
                }
                if (stmtExpr &&
                    !targetOnlyHeaderRead(stmtExpr, targetName, targetPath)) {
                    return false;
                }
            }
            return true;
        }
        for (const ClosureCapture& capture :
             closure->captures) {
            if (capture.name == targetName) {
                return false;
            }
        }
        return true;
    }
    if (const auto* fstring =
            dynamic_cast<const FStringExpr*>(expr)) {
        for (const auto& part : fstring->parts) {
            if (part.expr &&
                !targetOnlyHeaderRead(part.expr.get(), targetName, targetPath)) {
                return false;
            }
        }
        return true;
    }
    // A branch side expression: the condition or
    // scrutinee and every branch statement mention
    // the target only as a header read's receiver.
    // Branch statements other than expression, bind,
    // assign, and return keep the conflict through
    // the mentioning default.
    const auto blockHeaderOnly =
        [&](const BlockStmt* block) {
            if (!block) {
                return true;
            }
            for (const auto& stmt : block->statements) {
                const Expr* stmtExpr = nullptr;
                if (const auto* exprStmt =
                        dynamic_cast<const ExprStmt*>(
                            stmt.get())) {
                    stmtExpr = exprStmt->expr.get();
                } else if (const auto* bind =
                               dynamic_cast<
                                   const BindingStmt*>(
                                   stmt.get())) {
                    if (bind->name == targetName ||
                        bind->tuplePattern) {
                        return false;
                    }
                    stmtExpr = bind->value.get();
                } else if (const auto* ret =
                               dynamic_cast<
                                   const ReturnStmt*>(
                                   stmt.get())) {
                    stmtExpr = ret->value.get();
                } else if (const auto* assign =
                               dynamic_cast<
                                   const AssignStmt*>(
                                   stmt.get())) {
                    if (!targetOnlyHeaderRead(
                            assign->target.get(),
                            targetName, targetPath) ||
                        !targetOnlyHeaderRead(
                            assign->value.get(), targetName, targetPath)) {
                        return false;
                    }
                    continue;
                } else {
                    return false;
                }
                if (stmtExpr &&
                    !targetOnlyHeaderRead(stmtExpr, targetName, targetPath)) {
                    return false;
                }
            }
            return true;
        };
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        return targetOnlyHeaderRead(
                   ifExpr->condition.get(), targetName, targetPath) &&
            blockHeaderOnly(ifExpr->thenBlock.get()) &&
            blockHeaderOnly(ifExpr->elseBlock.get());
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (!targetOnlyHeaderRead(pick->value.get(), targetName, targetPath)) {
            return false;
        }
        for (const PickBranch& branch : pick->branches) {
            for (const std::string& binding :
                 branch.bindings) {
                if (binding == targetName) {
                    return false;
                }
            }
            if (!blockHeaderOnly(branch.body.get())) {
                return false;
            }
        }
        return true;
    }
    return !exprMentionsName(expr, targetName);
}

// A scan iterable beside/around the proven
// store (integrasi65 residual): scanning the
// target place itself, or its full `span()`,
// reads the elements in place -- it drops,
// extracts, and stores nothing, and the scan
// body statements are judged on their own by
// the proof walk, so a pop, a clear, or a
// second store inside that scan still keeps
// the conflict through its own arm. Index
// expressions inside the place are judged as
// header reads. Every other iterable form (a
// call that could drain the target, a
// `clone()` copying its elements out, a
// sub-span) keeps the ordinary side-expression
// rule.
bool targetOnlyScanIterable(
    const Expr* expr, const std::string& targetName,
    const std::vector<std::string>& targetPath) {
    if (!expr) {
        return true;
    }
    const Expr* placeExpr = expr;
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(placeExpr)) {
        placeExpr = borrow->target.get();
    } else if (const auto* call =
                   dynamic_cast<const CallExpr*>(placeExpr)) {
        const auto* member =
            dynamic_cast<const MemberExpr*>(
                call->callee.get());
        if (member && call->args.empty() &&
            member->member == "span") {
            placeExpr = member->object.get();
        }
    }
    if (const auto place = placeRootAndPath(placeExpr);
        place.has_value() &&
        place->first == targetName) {
        const Expr* node = placeExpr;
        while (node) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        node)) {
                node = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(
                               node)) {
                if (!targetOnlyHeaderRead(
                        index->index.get(), targetName,
                        targetPath)) {
                    return false;
                }
                node = index->object.get();
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(
                               node)) {
                node = borrow->target.get();
            } else {
                break;
            }
        }
        return true;
    }
    return targetOnlyHeaderRead(expr, targetName,
                                targetPath);
}

// An aggregate literal that moves the named value
// exactly once and nothing else that could run user
// code or drop it on the way (`Bag { fs: vec[m] }`,
// `Some(m)`, `map { 1: m }` with proven-distinct
// literal keys): the helper-store proof's stored
// argument form beside the plain ident. Any other
// ident leaf, a call, a projection, a capturing
// closure, or a Map/Set literal whose keys are not
// proven distinct literals keeps the conflict,
// exactly as the call-site aggregate grammar does.
bool aggregateMovesValueOnce(const Expr* expr,
                             const std::string& valueName) {
    int moves = 0;
    const std::function<bool(const Expr*)> walk =
        [&](const Expr* node) -> bool {
        if (!node) {
            return false;
        }
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(node)) {
            if (ident->name != valueName) {
                return false;
            }
            ++moves;
            return moves == 1;
        }
        if (const auto* array =
                dynamic_cast<const ArrayExpr*>(node)) {
            const int movesBefore = moves;
            for (size_t i = 0; i < array->elements.size();
                 ++i) {
                if (array->isMap && i % 2 == 0) {
                    continue;
                }
                if (!walk(array->elements[i].get())) {
                    return false;
                }
            }
            if ((array->isMap || array->isSet) &&
                moves > movesBefore) {
                const size_t stride = array->isMap ? 2 : 1;
                if (array->elements.size() > stride) {
                    std::set<std::string> seen;
                    for (size_t i = 0;
                         i < array->elements.size();
                         i += stride) {
                        const Expr* key =
                            array->elements[i].get();
                        std::string spelling;
                        if (const auto* boolean =
                                dynamic_cast<const BoolExpr*>(
                                    key)) {
                            spelling =
                                boolean->value ? "b:1" : "b:0";
                        } else if (const auto* text =
                                       dynamic_cast<
                                           const StringExpr*>(
                                           key)) {
                            spelling = "s:" + text->value;
                        } else if (const auto* ch =
                                       dynamic_cast<
                                           const CharExpr*>(
                                           key)) {
                            spelling = "c:" +
                                std::to_string(ch->value);
                        } else {
                            const IntExpr* integer =
                                dynamic_cast<const IntExpr*>(
                                    key);
                            std::string sign;
                            if (const auto* unary =
                                    dynamic_cast<
                                        const UnaryExpr*>(key);
                                unary && unary->op == "-") {
                                integer = dynamic_cast<
                                    const IntExpr*>(
                                    unary->operand.get());
                                sign = "-";
                            }
                            if (integer &&
                                !integer->value.empty() &&
                                std::all_of(
                                    integer->value.begin(),
                                    integer->value.end(),
                                    [](char c) {
                                        return c >= '0' &&
                                               c <= '9';
                                    }) &&
                                !(integer->value.size() > 1 &&
                                  integer->value.front() ==
                                      '0')) {
                                spelling = "i:" + sign +
                                           integer->value;
                            }
                        }
                        if (spelling.empty() ||
                            !seen.insert(spelling).second) {
                            return false;
                        }
                    }
                }
            }
            return true;
        }
        if (const auto* shape =
                dynamic_cast<const ShapeInitExpr*>(node)) {
            for (const ShapeInitField& field :
                 shape->fields) {
                if (!walk(field.value.get())) {
                    return false;
                }
            }
            return true;
        }
        if (const auto* tuple =
                dynamic_cast<const TupleExpr*>(node)) {
            for (const auto& element : tuple->elements) {
                if (!walk(element.get())) {
                    return false;
                }
            }
            return true;
        }
        if (const auto* call =
                dynamic_cast<const CallExpr*>(node)) {
            const auto* calleeIdent =
                dynamic_cast<const IdentExpr*>(
                    call->callee.get());
            const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get());
            const auto* memberObject =
                member ? dynamic_cast<const IdentExpr*>(
                             member->object.get())
                       : nullptr;
            const bool wrapperCall =
                call->args.size() == 1 &&
                ((calleeIdent &&
                  (calleeIdent->name == "Some" ||
                   calleeIdent->name == "Ok" ||
                   calleeIdent->name == "Err")) ||
                 (member && member->member == "new" &&
                  memberObject &&
                  memberObject->name == "Anchor"));
            return wrapperCall &&
                   walk(call->args.front().get());
        }
        if (const auto* closure =
                dynamic_cast<const ClosureExpr*>(node)) {
            return closure->captures.empty();
        }
        return dynamic_cast<const BoolExpr*>(node) ||
               dynamic_cast<const IntExpr*>(node) ||
               dynamic_cast<const FloatExpr*>(node) ||
               dynamic_cast<const CharExpr*>(node) ||
               dynamic_cast<const StringExpr*>(node);
    };
    return walk(expr) && moves == 1;
}


} // namespace ownership_detail

// Harmless helper-body side expression (see the
// declaration in ownership.h): the integrasi59
// grammar plus plain-`fn` calls, f-strings,
// println/print, and branch expressions whose tails
// are side expressions. A plain `fn` callee cannot
// reach the stored value or the container: it
// receives only side arguments (no borrow argument,
// no value or bound-result mention), so whatever it
// computes, prints, or drops is its own. A closure
// variable callee could capture the container, a
// method callee could alias it through its
// receiver, and a foreign callee is admitted only
// on the same argument rule (it receives no pointer
// to either place).
bool OwnershipChecker::harmlessHelperSideExpr(
    const Expr* expr, const std::string& valueName,
    const std::string& boundResultName,
    const std::set<std::string>* sideClosures) const {
    if (!expr) {
        return false;
    }
    const auto forbidden = [&](const std::string& name) {
        return name == valueName ||
            (!boundResultName.empty() &&
             name == boundResultName);
    };
    if (dynamic_cast<const BoolExpr*>(expr) ||
        dynamic_cast<const IntExpr*>(expr) ||
        dynamic_cast<const FloatExpr*>(expr) ||
        dynamic_cast<const CharExpr*>(expr) ||
        dynamic_cast<const StringExpr*>(expr)) {
        return true;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        return !forbidden(ident->name);
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        // A projection of the value itself
        // (`bag.fs`) is not a header read; only the
        // header call below admits the value place.
        const auto place =
            placeRootAndPath(member->object.get());
        if (place.has_value() && forbidden(place->first)) {
            return false;
        }
        return harmlessHelperSideExpr(
            member->object.get(), valueName,
            boundResultName, sideClosures);
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        const auto place =
            placeRootAndPath(index->object.get());
        if (place.has_value() && forbidden(place->first)) {
            return false;
        }
        return harmlessHelperSideExpr(
                   index->object.get(), valueName,
                   boundResultName, sideClosures) &&
            harmlessHelperSideExpr(index->index.get(),
                                   valueName,
                                   boundResultName, sideClosures);
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr)) {
        return harmlessHelperSideExpr(
            unary->operand.get(), valueName,
            boundResultName, sideClosures);
    }
    if (const auto* binary =
            dynamic_cast<const BinaryExpr*>(expr)) {
        return harmlessHelperSideExpr(
                   binary->left.get(), valueName,
                   boundResultName, sideClosures) &&
            harmlessHelperSideExpr(binary->right.get(),
                                   valueName,
                                   boundResultName, sideClosures);
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            if (!harmlessHelperSideExpr(
                    element.get(), valueName,
                    boundResultName, sideClosures)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            if (!harmlessHelperSideExpr(
                    element.get(), valueName,
                    boundResultName, sideClosures)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field : shape->fields) {
            if (!harmlessHelperSideExpr(
                    field.value.get(), valueName,
                    boundResultName, sideClosures)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        // A closure literal beside the store captures
        // neither the value nor the bound result; a
        // capture of the proven target is decided by
        // the target scan over the side expressions.
        for (const ClosureCapture& capture :
             closure->captures) {
            if (forbidden(capture.name)) {
                return false;
            }
        }
        return true;
    }
    if (const auto* fstring =
            dynamic_cast<const FStringExpr*>(expr)) {
        // Interpolation runs `Show` on each part: a
        // side part (a literal, a header read, a
        // compute result) shows only its own value.
        for (const auto& part : fstring->parts) {
            if (part.expr &&
                !harmlessHelperSideExpr(
                    part.expr.get(), valueName,
                    boundResultName, sideClosures)) {
                return false;
            }
        }
        return true;
    }
    const auto sideBlock =
        [&](const BlockStmt* block) {
            if (!block || block->statements.empty()) {
                return false;
            }
            for (size_t i = 0;
                 i < block->statements.size(); ++i) {
                const Stmt* stmt =
                    block->statements[i].get();
                const bool last =
                    i + 1 == block->statements.size();
                if (const auto* exprStmt =
                        dynamic_cast<const ExprStmt*>(
                            stmt)) {
                    if (!harmlessHelperSideExpr(
                            exprStmt->expr.get(),
                            valueName,
                            boundResultName, sideClosures)) {
                        return false;
                    }
                } else if (const auto* bind =
                               dynamic_cast<
                                   const BindingStmt*>(
                                   stmt)) {
                    if (bind->tuplePattern ||
                        forbidden(bind->name) ||
                        !harmlessHelperSideExpr(
                            bind->value.get(), valueName,
                            boundResultName, sideClosures)) {
                        return false;
                    }
                } else if (const auto* assign =
                               dynamic_cast<
                                   const AssignStmt*>(
                                   stmt)) {
                    const auto place = placeRootAndPath(
                        assign->target.get());
                    if (!place.has_value() ||
                        forbidden(place->first) ||
                        !harmlessHelperSideExpr(
                            assign->value.get(),
                            valueName,
                            boundResultName, sideClosures)) {
                        return false;
                    }
                } else if (const auto* ret =
                               dynamic_cast<
                                   const ReturnStmt*>(
                                   stmt)) {
                    // A return inside a side branch
                    // leaves the helper; the proof's
                    // return handling decides it, never
                    // the side grammar.
                    (void)ret;
                    return false;
                } else {
                    return false;
                }
                (void)last;
            }
            return true;
        };
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        return harmlessHelperSideExpr(
                   ifExpr->condition.get(), valueName,
                   boundResultName, sideClosures) &&
            sideBlock(ifExpr->thenBlock.get()) &&
            sideBlock(ifExpr->elseBlock.get());
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (!harmlessHelperSideExpr(pick->value.get(),
                                    valueName,
                                    boundResultName, sideClosures) ||
            pick->branches.empty()) {
            return false;
        }
        for (const PickBranch& branch : pick->branches) {
            for (const std::string& binding :
                 branch.bindings) {
                if (forbidden(binding)) {
                    return false;
                }
            }
            if (!sideBlock(branch.body.get())) {
                return false;
            }
        }
        return true;
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        const auto* calleeIdent =
            dynamic_cast<const IdentExpr*>(
                call->callee.get());
        const auto* member =
            dynamic_cast<const MemberExpr*>(
                call->callee.get());
        const auto argsSide = [&] {
            for (const auto& arg : call->args) {
                // No mutable borrow argument: a
                // `ref mut` place handed to a side
                // call is a place it could store
                // into or drop from, exactly the
                // alias reach the proof excludes.
                // A shared `ref` borrow of a side
                // place (`view_of(ref xs)`,
                // integrasi65 residual) only reads
                // through the view, exactly as
                // passing a `ref` parameter place
                // already does; a borrow of the
                // proven target is decided by the
                // target scan over the side
                // expressions.
                if (const auto* borrow =
                        dynamic_cast<const BorrowExpr*>(
                            arg.get())) {
                    if (borrow->isMutable ||
                        !harmlessHelperSideExpr(
                            borrow->target.get(),
                            valueName, boundResultName,
                            sideClosures)) {
                        return false;
                    }
                    continue;
                }
                if (typeOfExpr(arg.get()).viewKind ==
                        "ref mut" ||
                    !harmlessHelperSideExpr(
                        arg.get(), valueName,
                        boundResultName, sideClosures)) {
                    return false;
                }
            }
            return true;
        };
        // Choice wrapper / Anchor.new: moves its
        // payload, runs no user code.
        const bool wrapper =
            calleeIdent && !calleeIdent->name.empty() &&
            calleeIdent->name.front() >= 'A' &&
            calleeIdent->name.front() <= 'Z';
        const auto* memberObject =
            member ? dynamic_cast<const IdentExpr*>(
                         member->object.get())
                   : nullptr;
        const bool anchorNew =
            member && member->member == "new" &&
            memberObject &&
            memberObject->name == "Anchor" &&
            call->args.size() == 1;
        if (wrapper || anchorNew) {
            return argsSide();
        }
        if (calleeIdent &&
            (calleeIdent->name == "println" ||
             calleeIdent->name == "print")) {
            return argsSide();
        }
        if (member &&
            (member->member == "len" || member->member == "chars_count" ||
             member->member == "is_empty" ||
             member->member == "capacity")) {
            // Header read of any place, the value and
            // the target included: it drops nothing
            // and reads only the header. The
            // receiver may spell the place's full
            // `span()` (`kept.span().len()`,
            // integrasi65 residual).
            const Expr* receiver = member->object.get();
            if (const auto* spanCall =
                    dynamic_cast<const CallExpr*>(
                        receiver)) {
                if (const auto* spanMember =
                        dynamic_cast<const MemberExpr*>(
                            spanCall->callee.get());
                    spanMember &&
                    spanCall->args.empty() &&
                    spanMember->member == "span") {
                    receiver = spanMember->object.get();
                }
            }
            const auto place =
                placeRootAndPath(receiver);
            if (!place.has_value()) {
                // A header read of a side call
                // result (`view_of(ref xs).len()`,
                // integrasi65 residual): the
                // receiver is judged as a side
                // expression, and reading its
                // header drops nothing of the
                // value or the target (a receiver
                // borrowing the target is decided
                // by the target scan).
                return harmlessHelperSideExpr(
                           member->object.get(),
                           valueName, boundResultName,
                           sideClosures) &&
                       argsSide();
            }
            if (!boundResultName.empty() &&
                place->first == boundResultName) {
                return false;
            }
            return argsSide();
        }
        if (member && member->member == "span" &&
            call->args.empty()) {
            // A full-span view of a side place
            // (`scan n over xs.span()`, integrasi64
            // residual): it borrows the receiver
            // header and elements read-only for
            // the scan, drops nothing, and runs
            // no user code. A span of the value
            // or the bound result is not side.
            const auto place =
                placeRootAndPath(member->object.get());
            if (!place.has_value() ||
                forbidden(place->first)) {
                return false;
            }
            return harmlessHelperSideExpr(
                member->object.get(), valueName,
                boundResultName, sideClosures);
        }
        if (member && member->member == "to_string" &&
            call->args.empty() &&
            dynamic_cast<const StringExpr*>(
                member->object.get())) {
            return true;
        }
        // Plain-`fn` call (`return compute()`): a
        // resolved function signature, never a
        // closure variable (no signature) and never
        // a method (receiver alias reach).
        if (calleeIdent && !forbidden(calleeIdent->name) &&
            resolveCallSignature(call->callee.get())) {
            return argsSide();
        }
        // A local closure variable the proof walk
        // registered as side (`val g = || 7` beside
        // the store, `return g()`, integrasi61
        // residual): its captures are body locals or
        // parameter places beside the store, never
        // the value or the bound result, and its
        // body is a side expression, so calling it
        // reaches neither the value nor the target
        // (a captured parameter aliasing the target
        // conflicts at the call site's own borrow).
        // A closure parameter is never registered:
        // the caller's closure could capture the
        // container itself.
        if (calleeIdent && sideClosures &&
            sideClosures->count(calleeIdent->name)) {
            return argsSide();
        }
        // A user method compute call beside the store
        // (`var c = Counter { n: 0 }; kept.push(bag);
        // return c.bump()`, integrasi61 residual):
        // the receiver is a side place and the
        // arguments are side with no borrow, so the
        // callee's only inputs are its own receiver
        // and arguments, exactly as a plain `fn`
        // compute call's are. A receiver naming the
        // proven target is decided by the target
        // scan over the side expressions (a header
        // read only); a builtin method keeps its
        // own arms above.
        if (member) {
            const auto methodSig =
                resolveMethodSignature(
                    call->callee.get());
            if (methodSig.has_value() &&
                !methodSig->isBuiltin) {
                const auto place = placeRootAndPath(
                    member->object.get());
                if (place.has_value() &&
                    forbidden(place->first)) {
                    return false;
                }
                return harmlessHelperSideExpr(
                           member->object.get(),
                           valueName,
                           boundResultName,
                           sideClosures) &&
                    argsSide();
            }
        }
        return false;
    }
    return false;
}

} // namespace claw::frontend
