#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace claw::frontend {

// Indirect whole-value replacement inside `drop`
// (integrasi69 residual). The direct form
// `self = ...` inside `implements T with Drop` is
// rejected in sema_statements.cpp (CAT0109): the
// replacement's user drop would never run. The same
// danger through a helper (`replace(ref mut self)`),
// a method (`self.reset()`), a generic or transitive
// helper, an alias of `self`, a closure parameter, a
// bound dispatch, or an unknown/imported callee
// passed the check, because no summary recorded
// which `ref mut` parameters a body may replace
// whole.
//
// This pass computes that summary from the module's
// own bodies to a fixpoint: a parameter (counting a
// method receiver as parameter 0) may be replaced
// when the body assigns a whole value to it or to
// an alias of it, forwards it to a callee whose
// matching parameter may be replaced, calls a
// method on it whose receiver may be replaced, or
// hands it to a callee this module cannot prove
// non-replacing (an imported or `fn`-valued callee,
// an unresolved contract dispatch). Field mutation
// and whole field replacement never mark a
// parameter: the fields drop after `drop` returns,
// so a sentinel helper (`guard.id = -1`) and a
// field helper (`replace_inner(ref mut self.inner)`)
// stay exact. A `Drop` body is then walked with a
// reporter: every site that may replace the whole
// `self` value reports the same CAT0109 as the
// direct form, once per site. The direct
// `self = ...` statement itself is skipped here;
// sema_statements.cpp already reports it.
//
// Alias laundering through aggregates needs no
// tracking: storing a `ref mut` carrier in a shape
// field, tuple, Vec element, or `Maybe` payload,
// and returning a `ref mut` view from a safe
// function, are already rejected by the type
// rules, and assigning through a captured alias
// inside a closure is CAT0114. The alias forms
// that remain are a plain carrier copy, an
// if/pick tail, and shadowing, all tracked below
// with lexical scopes.

namespace {

struct DeclInfo {
    const FnDecl* fn = nullptr;
    std::string receiverType;
    std::set<std::string> typeParams;
    bool isMethod = false;
    bool isDrop = false;
    std::set<size_t> mayReplace;
};

struct ClosureInfo {
    std::set<size_t> mayReplaceParams;
};

bool isBuiltinCalleeName(const std::string& name) {
    return name == "print" || name == "println" ||
           name == "errno";
}

// Method names the builtin types and contracts
// provide without replacing the whole receiver.
// A local implementation of the same name is
// resolved first and judged by its own body, so
// this list only decides unresolved receivers
// (builtin containers, derived Show/Hash/...).
bool isBuiltinMethodName(const std::string& name) {
    static const std::set<std::string> names = {
        "alloc", "as_c_str", "as_str", "capacity",
        "chars", "clear", "clone", "contains",
        "default", "drop", "equal", "get", "get_mut",
        "hash", "insert", "is_empty", "len", "pop",
        "push", "remove", "replace", "reset", "show",
        "span", "swap_remove", "to_string", "try_alloc",
        "try_get", "try_get_mut", "try_push",
        "try_span",
    };
    return names.count(name) != 0;
}

bool startsUpper(const std::string& name) {
    return !name.empty() &&
           std::isupper(
               static_cast<unsigned char>(name[0])) != 0;
}

struct Walker {
    const std::unordered_map<std::string,
                             std::vector<size_t>>&
        freeFns;
    const std::unordered_map<std::string,
                             std::vector<size_t>>&
        methods;
    const std::vector<DeclInfo>& decls;
    // Marks a root parameter as may-replaced at a
    // site. In summary mode this grows the current
    // declaration's set; in Drop-report mode it
    // reports CAT0109 for the `self` root.
    std::function<void(size_t, const AstNode*)> mark;
    // Receiver type of the body being walked (empty
    // for a free function), for `self.method()`.
    std::string receiverType;
    // Type parameters of the body being walked: a
    // method call on a whole alias of such a type
    // is bound dispatch to an implementation this
    // module cannot see, never a builtin method.
    std::set<std::string> typeParams;

    // Lexical scopes: name -> alias roots (empty set
    // shadows an outer alias), closure summaries,
    // and declared type names for method lookup.
    std::vector<std::map<std::string, std::set<size_t>>>
        aliasScopes;
    std::vector<std::map<std::string, ClosureInfo>>
        closureScopes;
    std::vector<std::map<std::string, std::string>>
        typeScopes;

    void pushScope() {
        aliasScopes.emplace_back();
        closureScopes.emplace_back();
        typeScopes.emplace_back();
    }
    void popScope() {
        aliasScopes.pop_back();
        closureScopes.pop_back();
        typeScopes.pop_back();
    }

    std::set<size_t> lookupAlias(
        const std::string& name) const {
        for (auto it = aliasScopes.rbegin();
             it != aliasScopes.rend(); ++it) {
            const auto found = it->find(name);
            if (found != it->end()) {
                return found->second;
            }
        }
        return {};
    }

    const ClosureInfo* lookupClosure(
        const std::string& name) const {
        for (auto it = closureScopes.rbegin();
             it != closureScopes.rend(); ++it) {
            const auto found = it->find(name);
            if (found != it->end()) {
                return &found->second;
            }
        }
        return nullptr;
    }

    std::string lookupTypeName(
        const std::string& name) const {
        if (name == "self" && !receiverType.empty()) {
            return receiverType;
        }
        for (auto it = typeScopes.rbegin();
             it != typeScopes.rend(); ++it) {
            const auto found = it->find(name);
            if (found != it->end()) {
                return found->second;
            }
        }
        return {};
    }

    void bindName(const std::string& name,
                  std::set<size_t> roots,
                  const std::string& typeName) {
        if (name.empty() || name == "_") {
            return;
        }
        aliasScopes.back()[name] = std::move(roots);
        closureScopes.back().erase(name);
        if (!typeName.empty()) {
            typeScopes.back()[name] = typeName;
        } else {
            typeScopes.back().erase(name);
        }
    }

    // Roots an expression names as a whole-value
    // `ref mut` alias: the carrier itself, an
    // explicit mutable borrow of it, or an if/pick
    // tail producing either. Empty for a field,
    // element, or computed value.
    std::set<size_t> aliasRootsOf(const Expr* expr) {
        if (!expr) {
            return {};
        }
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(expr)) {
            return lookupAlias(ident->name);
        }
        if (const auto* borrow =
                dynamic_cast<const BorrowExpr*>(expr)) {
            if (!borrow->isMutable) {
                return {};
            }
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(
                        borrow->target.get())) {
                return lookupAlias(ident->name);
            }
            return {};
        }
        if (const auto* ifExpr =
                dynamic_cast<const IfExpr*>(expr)) {
            std::set<size_t> roots =
                blockTailRoots(ifExpr->thenBlock.get());
            const auto other =
                blockTailRoots(ifExpr->elseBlock.get());
            roots.insert(other.begin(), other.end());
            return roots;
        }
        if (const auto* pick =
                dynamic_cast<const PickExpr*>(expr)) {
            std::set<size_t> roots;
            for (const auto& branch : pick->branches) {
                const auto tail =
                    blockTailRoots(branch.body.get());
                roots.insert(tail.begin(), tail.end());
            }
            return roots;
        }
        return {};
    }

    std::set<size_t> blockTailRoots(
        const BlockStmt* block) {
        if (!block || block->statements.empty()) {
            return {};
        }
        const auto* tail =
            dynamic_cast<const ExprStmt*>(
                block->statements.back().get());
        if (!tail) {
            return {};
        }
        return aliasRootsOf(tail->expr.get());
    }

    void markRoots(const std::set<size_t>& roots,
                   const AstNode* site) {
        for (const size_t root : roots) {
            mark(root, site);
        }
    }

    // Summary of a closure literal: which of its
    // parameters the body may replace whole. The
    // body is walked with closure parameters as
    // roots 0..n-1 in a fresh alias space; captures
    // of outer aliases are not marked here because
    // assigning or forwarding a captured `ref mut`
    // carrier inside a closure is already CAT0114.
    ClosureInfo closureInfoOf(
        const ClosureExpr* closure) {
        ClosureInfo info;
        Walker inner{freeFns, methods, decls,
                     [&info](size_t root,
                             const AstNode*) {
                         info.mayReplaceParams.insert(root);
                     },
                     receiverType, typeParams};
        inner.pushScope();
        for (size_t i = 0; i < closure->params.size();
             ++i) {
            const auto& param = closure->params[i];
            inner.bindName(
                param.name, {i},
                param.type ? param.type->name
                           : std::string{});
        }
        if (closure->bodyBlock) {
            inner.walkBlock(closure->bodyBlock.get());
        }
        if (closure->bodyExpr) {
            inner.walkExpr(closure->bodyExpr.get());
        }
        return info;
    }

    void applySummary(
        const std::vector<size_t>& candidates,
        size_t paramOffset, const CallExpr* call) {
        std::set<size_t> mayReplace;
        for (const size_t index : candidates) {
            mayReplace.insert(
                decls[index].mayReplace.begin(),
                decls[index].mayReplace.end());
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            if (mayReplace.count(i + paramOffset) == 0) {
                continue;
            }
            markRoots(
                aliasRootsOf(call->args[i].get()), call);
        }
    }

    void walkCall(const CallExpr* call) {
        const Expr* callee = call->callee.get();
        bool handled = false;
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(callee)) {
            if (const ClosureInfo* closure =
                    lookupClosure(ident->name)) {
                for (size_t i = 0;
                     i < call->args.size(); ++i) {
                    if (closure->mayReplaceParams.count(
                            i) != 0) {
                        markRoots(aliasRootsOf(
                                      call->args[i].get()),
                                  call);
                    }
                }
                handled = true;
            } else if (const auto found =
                           freeFns.find(ident->name);
                       found != freeFns.end()) {
                applySummary(found->second, 0, call);
                handled = true;
            } else if (isBuiltinCalleeName(ident->name) ||
                       startsUpper(ident->name)) {
                // Prelude output, or a choice
                // constructor: neither replaces a
                // whole argument.
                handled = true;
            }
        } else if (const auto* member =
                       dynamic_cast<const MemberExpr*>(
                           callee)) {
            handled = walkMethodCall(member, call);
        } else if (const auto* closure =
                       dynamic_cast<const ClosureExpr*>(
                           callee)) {
            const ClosureInfo info =
                closureInfoOf(closure);
            for (size_t i = 0; i < call->args.size();
                 ++i) {
                if (info.mayReplaceParams.count(i) != 0) {
                    markRoots(
                        aliasRootsOf(call->args[i].get()),
                        call);
                }
            }
            handled = true;
        }
        if (!handled) {
            // An unknown callee (imported, `fn`-valued,
            // foreign, or computed) may replace any
            // whole value handed to it.
            for (const auto& arg : call->args) {
                markRoots(aliasRootsOf(arg.get()), call);
            }
        }
        walkExpr(callee);
        for (const auto& arg : call->args) {
            walkExpr(arg.get());
        }
    }

    bool walkMethodCall(const MemberExpr* member,
                        const CallExpr* call) {
        const Expr* object = member->object.get();
        const std::set<size_t> receiverRoots =
            aliasRootsOf(object);
        std::string typeName;
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(object)) {
            typeName = lookupTypeName(ident->name);
        }
        if (!typeName.empty()) {
            const auto found = methods.find(
                typeName + "." + member->member);
            if (found != methods.end()) {
                std::set<size_t> mayReplace;
                for (const size_t index : found->second) {
                    mayReplace.insert(
                        decls[index].mayReplace.begin(),
                        decls[index].mayReplace.end());
                }
                if (mayReplace.count(0) != 0) {
                    markRoots(receiverRoots, call);
                }
                applySummary(found->second, 1, call);
                return true;
            }
        }
        if (isBuiltinMethodName(member->member) &&
            receiverRoots.empty()) {
            return true;
        }
        if (!receiverRoots.empty() &&
            typeParams.count(typeName) == 0 &&
            !typeName.empty()) {
            // A builtin container/string receiver, or
            // a derived/builtin contract method
            // (`show`, `hash`, ...) on a concrete
            // type, never replaces the whole
            // receiver. The same names on a type
            // parameter are bound dispatch to an
            // unseen implementation and mark below.
            static const std::set<std::string>
                builtinTypes = {
                    "Anchor", "Arena", "Array", "Map",
                    "Pool", "Queue", "Set", "Span",
                    "Str", "String", "Vec",
                };
            static const std::set<std::string>
                derivedMethods = {
                    "clone", "default", "equal",
                    "hash", "show",
                };
            if (builtinTypes.count(typeName) != 0 ||
                derivedMethods.count(member->member) !=
                    0) {
                return true;
            }
        }
        // Unresolved dispatch (a bound contract
        // method, an imported implementation, a
        // module function): the receiver and any
        // whole argument may be replaced.
        markRoots(receiverRoots, call);
        for (const auto& arg : call->args) {
            markRoots(aliasRootsOf(arg.get()), call);
        }
        return true;
    }

    void walkExpr(const Expr* expr) {
        if (!expr) {
            return;
        }
        if (const auto* call =
                dynamic_cast<const CallExpr*>(expr)) {
            walkCall(call);
            return;
        }
        if (const auto* closure =
                dynamic_cast<const ClosureExpr*>(expr)) {
            // A closure literal that is not bound to a
            // name or called directly may be called
            // later by whoever receives it; its
            // parameters are judged at that call, and
            // captured-alias replacement inside it is
            // already CAT0114, so nothing marks here.
            (void)closure;
            return;
        }
        if (const auto* binary =
                dynamic_cast<const BinaryExpr*>(expr)) {
            walkExpr(binary->left.get());
            walkExpr(binary->right.get());
            return;
        }
        if (const auto* unary =
                dynamic_cast<const UnaryExpr*>(expr)) {
            walkExpr(unary->operand.get());
            return;
        }
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(expr)) {
            walkExpr(member->object.get());
            return;
        }
        if (const auto* index =
                dynamic_cast<const IndexExpr*>(expr)) {
            walkExpr(index->object.get());
            walkExpr(index->index.get());
            return;
        }
        if (const auto* borrow =
                dynamic_cast<const BorrowExpr*>(expr)) {
            walkExpr(borrow->target.get());
            return;
        }
        if (const auto* tuple =
                dynamic_cast<const TupleExpr*>(expr)) {
            for (const auto& element : tuple->elements) {
                walkExpr(element.get());
            }
            return;
        }
        if (const auto* array =
                dynamic_cast<const ArrayExpr*>(expr)) {
            for (const auto& element : array->elements) {
                walkExpr(element.get());
            }
            return;
        }
        if (const auto* shape =
                dynamic_cast<const ShapeInitExpr*>(expr)) {
            for (const auto& field : shape->fields) {
                walkExpr(field.value.get());
            }
            return;
        }
        if (const auto* fstring =
                dynamic_cast<const FStringExpr*>(expr)) {
            for (const auto& part : fstring->parts) {
                walkExpr(part.expr.get());
            }
            return;
        }
        if (const auto* ifExpr =
                dynamic_cast<const IfExpr*>(expr)) {
            walkExpr(ifExpr->condition.get());
            pushScope();
            walkBlock(ifExpr->thenBlock.get());
            popScope();
            pushScope();
            walkBlock(ifExpr->elseBlock.get());
            popScope();
            return;
        }
        if (const auto* pick =
                dynamic_cast<const PickExpr*>(expr)) {
            walkExpr(pick->value.get());
            for (const auto& branch : pick->branches) {
                pushScope();
                for (const std::string& name :
                     branch.bindings) {
                    bindName(name, {}, {});
                }
                walkBlock(branch.body.get());
                popScope();
            }
            return;
        }
    }

    void walkBlock(const BlockStmt* block) {
        if (!block) {
            return;
        }
        for (const auto& stmt : block->statements) {
            walkStmt(stmt.get());
        }
    }

    void walkScopedBlock(const BlockStmt* block) {
        pushScope();
        walkBlock(block);
        popScope();
    }

    void walkStmt(const Stmt* stmt) {
        if (!stmt) {
            return;
        }
        if (const auto* block =
                dynamic_cast<const BlockStmt*>(stmt)) {
            walkScopedBlock(block);
            return;
        }
        if (const auto* exprStmt =
                dynamic_cast<const ExprStmt*>(stmt)) {
            walkExpr(exprStmt->expr.get());
            return;
        }
        if (const auto* ret =
                dynamic_cast<const ReturnStmt*>(stmt)) {
            walkExpr(ret->value.get());
            return;
        }
        if (const auto* assign =
                dynamic_cast<const AssignStmt*>(stmt)) {
            walkAssign(assign);
            return;
        }
        if (const auto* binding =
                dynamic_cast<const BindingStmt*>(stmt)) {
            walkBinding(binding);
            return;
        }
        if (const auto* tryStmt =
                dynamic_cast<const TryStmt*>(stmt)) {
            walkExpr(tryStmt->expr.get());
            bindName(tryStmt->name, {}, {});
            pushScope();
            bindName(tryStmt->failName, {}, {});
            walkBlock(tryStmt->failBlock.get());
            popScope();
            return;
        }
        if (const auto* ifStmt =
                dynamic_cast<const IfStmt*>(stmt)) {
            walkExpr(ifStmt->condition.get());
            walkScopedBlock(ifStmt->thenBlock.get());
            walkScopedBlock(ifStmt->elseBlock.get());
            return;
        }
        if (const auto* loop =
                dynamic_cast<const LoopStmt*>(stmt)) {
            walkExpr(loop->condition.get());
            walkScopedBlock(loop->body.get());
            return;
        }
        if (const auto* scan =
                dynamic_cast<const ScanStmt*>(stmt)) {
            walkExpr(scan->iterable.get());
            pushScope();
            bindName(scan->itemName, {}, {});
            bindName(scan->indexName, {}, {});
            walkBlock(scan->body.get());
            popScope();
            return;
        }
        if (const auto* scope =
                dynamic_cast<const ScopeStmt*>(stmt)) {
            walkScopedBlock(scope->body.get());
            return;
        }
        if (const auto* pick =
                dynamic_cast<const PickStmt*>(stmt)) {
            walkExpr(pick->value.get());
            for (const auto& branch : pick->branches) {
                pushScope();
                for (const std::string& name :
                     branch.bindings) {
                    bindName(name, {}, {});
                }
                walkBlock(branch.body.get());
                popScope();
            }
            return;
        }
        if (const auto* raw =
                dynamic_cast<const RawStmt*>(stmt)) {
            walkScopedBlock(raw->body.get());
            return;
        }
    }

    void walkAssign(const AssignStmt* assign) {
        walkExpr(assign->value.get());
        const Expr* target = assign->target.get();
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(target)) {
            const std::set<size_t> roots =
                lookupAlias(ident->name);
            if (!roots.empty() && assign->op == "=") {
                // A `ref mut` rebind attempt is already
                // rejected by name (CAT0112); only a
                // whole-value write-through replaces.
                const bool rebind =
                    dynamic_cast<const BorrowExpr*>(
                        assign->value.get()) != nullptr;
                if (!rebind) {
                    markRoots(roots, assign);
                }
            }
            return;
        }
        // A field or element store replaces that
        // place, never the whole root; its object
        // and index expressions may still contain
        // replacing calls.
        walkExpr(target);
    }

    void walkBinding(const BindingStmt* binding) {
        const Expr* value = binding->value.get();
        std::string typeName =
            binding->type ? binding->type->name
                          : std::string{};
        if (const auto* shape =
                dynamic_cast<const ShapeInitExpr*>(
                    value)) {
            if (typeName.empty()) {
                typeName = shape->name;
            }
        }
        if (binding->tuplePattern) {
            walkExpr(value);
            std::function<void(const PickPattern*)>
                clear = [&](const PickPattern* pattern) {
                    if (!pattern) {
                        return;
                    }
                    if (!pattern->name.empty()) {
                        bindName(pattern->name, {}, {});
                    }
                    for (const auto& element :
                         pattern->elements) {
                        clear(element.get());
                    }
                };
            clear(binding->tuplePattern.get());
            return;
        }
        if (const auto* closure =
                dynamic_cast<const ClosureExpr*>(value)) {
            bindName(binding->name, {}, typeName);
            closureScopes.back()[binding->name] =
                closureInfoOf(closure);
            return;
        }
        const std::set<size_t> roots =
            aliasRootsOf(value);
        walkExpr(value);
        bindName(binding->name, roots, typeName);
    }
};

} // namespace

void SemanticAnalyzer::checkDropWholeReplacement(
    const ModuleDecl* module) {
    if (!module) {
        return;
    }
    std::vector<DeclInfo> decls;
    std::unordered_map<std::string,
                       std::vector<size_t>>
        freeFns;
    std::unordered_map<std::string,
                       std::vector<size_t>>
        methods;
    for (const auto& decl : module->declarations) {
        if (const auto* fn =
                dynamic_cast<const FnDecl*>(decl.get())) {
            if (!fn->body) {
                continue;
            }
            DeclInfo info;
            info.fn = fn;
            info.typeParams.insert(
                fn->typeParams.begin(),
                fn->typeParams.end());
            freeFns[fn->name].push_back(decls.size());
            decls.push_back(std::move(info));
        } else if (const auto* impl =
                       dynamic_cast<const ImplementsDecl*>(
                           decl.get())) {
            for (const auto& method : impl->methods) {
                if (!method->body) {
                    continue;
                }
                DeclInfo info;
                info.fn = method.get();
                info.receiverType = impl->typeName;
                info.typeParams.insert(
                    impl->typeParams.begin(),
                    impl->typeParams.end());
                info.typeParams.insert(
                    method->typeParams.begin(),
                    method->typeParams.end());
                info.isMethod = true;
                info.isDrop =
                    impl->contractName.has_value() &&
                    (*impl->contractName == "Drop" ||
                     *impl->contractName == "drop") &&
                    method->name == "drop";
                methods[impl->typeName + "." +
                        method->name]
                    .push_back(decls.size());
                decls.push_back(std::move(info));
            }
        }
    }
    if (decls.empty()) {
        return;
    }

    const auto walkDecl =
        [&](DeclInfo& info,
            const std::function<void(size_t,
                                     const AstNode*)>&
                mark) {
            Walker walker{freeFns, methods, decls, mark,
                          info.receiverType,
                          info.typeParams};
            walker.pushScope();
            for (size_t i = 0;
                 i < info.fn->params.size(); ++i) {
                const auto& param = info.fn->params[i];
                const bool refMut =
                    param.isSelf ||
                    (param.type &&
                     param.type->viewKind == "ref mut");
                walker.bindName(
                    param.name,
                    refMut ? std::set<size_t>{i}
                           : std::set<size_t>{},
                    param.type ? param.type->name
                               : std::string{});
            }
            walker.walkBlock(info.fn->body.get());
        };

    // Least fixpoint over every body in the module:
    // recursive and forward-referenced helpers
    // contribute exactly the parameters their own
    // bodies may replace.
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& info : decls) {
            walkDecl(info, [&](size_t root,
                               const AstNode*) {
                if (info.mayReplace.insert(root)
                        .second) {
                    changed = true;
                }
            });
        }
    }

    for (auto& info : decls) {
        if (!info.isDrop) {
            continue;
        }
        std::set<const AstNode*> reported;
        walkDecl(info, [&](size_t root,
                           const AstNode* site) {
            if (root != 0 || !site ||
                !reported.insert(site).second) {
                return;
            }
            // The direct `self = ...` statement is
            // reported by sema_statements.cpp with
            // this same diagnostic; do not restate it.
            if (const auto* assign =
                    dynamic_cast<const AssignStmt*>(
                        site)) {
                if (const auto* ident =
                        dynamic_cast<const IdentExpr*>(
                            assign->target.get());
                    ident && ident->name == "self") {
                    return;
                }
            }
            reportError(
                site,
                "The whole value cannot be replaced "
                "inside its own `drop`: the replacement "
                "would never be dropped. Hint: mutate "
                "the fields to a sentinel instead, for "
                "example `self.fd = -1`, and let the "
                "fields drop after `drop` returns.",
                "CAT0109");
        });
    }
}

} // namespace claw::frontend
