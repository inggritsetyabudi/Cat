#include "claw_semantic/type_checking/drop_replace_summary.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace claw::frontend {

// See drop_replace_summary.h. The walker tracks, per
// body, which root parameters an expression names as a
// whole-value `ref mut` alias (the carrier itself, an
// explicit mutable borrow of it, an if/pick tail, a
// plain carrier copy, shadowing tracked lexically) and
// marks a root when the body may replace that whole
// value: a whole assign to the alias (plain or
// compound), forwarding it to a callee whose matching
// parameter may be replaced, a method/operator call
// whose receiver or argument may be replaced, or
// handing it to a callee with no proven summary.
//
// Alias laundering through aggregates needs no
// tracking: storing a `ref mut` carrier in a shape
// field, tuple, Vec element, or `Maybe` payload, and
// returning a `ref mut` view from a safe function, are
// already rejected by the type rules, and assigning
// through a captured alias inside a closure is
// CAT0114. A callable binding is tracked exactly only
// when its value is a closure literal or a direct alias
// of a known function (local, imported, or
// module-qualified) and the name is never assigned in
// the body; a reassigned callable, a `fn`-valued
// parameter, and any other computed callee stay
// unknown and mark conservatively, so a shadowed or
// rebound name can never borrow a safe summary.

namespace {

struct DeclInfo {
    const FnDecl* fn = nullptr;
    std::string receiverType;
    std::set<std::string> typeParams;
    bool isMethod = false;
    bool isDrop = false;
    std::set<size_t> mayReplace;
};

struct CallableInfo {
    bool known = false;
    std::set<size_t> mayReplaceParams;
};

bool isBuiltinCalleeName(const std::string& name) {
    return name == "print" || name == "println" ||
           name == "errno";
}

// Method names the builtin types and contracts
// provide without replacing the whole receiver.
// A local or imported implementation of the same name
// is resolved first and judged by its own summary, so
// this list only decides unresolved receivers
// (builtin containers, derived Show/Hash/...), and
// only when no whole-value alias is handed over as an
// argument.
bool isBuiltinMethodName(const std::string& name) {
    static const std::set<std::string> names = {
        "alloc", "as_c_str", "as_str", "capacity",
        "chars", "chars_count", "clear", "clone",
        "contains",
        "default", "drop", "equal", "get", "get_mut",
        "hash", "insert", "is_empty", "len", "pop",
        "push", "remove", "replace", "reset", "show",
        "span", "swap_remove", "to_string", "try_alloc",
        "try_get", "try_get_mut", "try_push",
        "try_span",
    };
    return names.count(name) != 0;
}

bool isScalarTypeName(const std::string& name) {
    static const std::set<std::string> scalarTypes = {
        "Bool", "Char", "Float32", "Float64",
        "Float128", "Int8", "Int16", "Int32", "Int64",
        "Str", "String", "UInt8", "UInt16", "UInt32",
        "UInt64", "USize",
    };
    return scalarTypes.count(name) != 0;
}

bool startsUpper(const std::string& name) {
    return !name.empty() &&
           std::isupper(
               static_cast<unsigned char>(name[0])) != 0;
}

// Names assigned anywhere in a body, nested closures
// included: a callable binding under such a name may
// hold a different value at a call than its binding
// form (a later loop iteration included), so it is
// never tracked exactly.
void collectAssignedNames(const Expr* expr,
                          std::set<std::string>& names);
void collectAssignedNames(const Stmt* stmt,
                          std::set<std::string>& names) {
    if (!stmt) {
        return;
    }
    if (const auto* block =
            dynamic_cast<const BlockStmt*>(stmt)) {
        for (const auto& inner : block->statements) {
            collectAssignedNames(inner.get(), names);
        }
    } else if (const auto* exprStmt =
                   dynamic_cast<const ExprStmt*>(stmt)) {
        collectAssignedNames(exprStmt->expr.get(), names);
    } else if (const auto* ret =
                   dynamic_cast<const ReturnStmt*>(stmt)) {
        collectAssignedNames(ret->value.get(), names);
    } else if (const auto* assign =
                   dynamic_cast<const AssignStmt*>(stmt)) {
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(
                    assign->target.get())) {
            names.insert(ident->name);
        }
        collectAssignedNames(assign->target.get(), names);
        collectAssignedNames(assign->value.get(), names);
    } else if (const auto* binding =
                   dynamic_cast<const BindingStmt*>(stmt)) {
        collectAssignedNames(binding->value.get(), names);
    } else if (const auto* tryStmt =
                   dynamic_cast<const TryStmt*>(stmt)) {
        collectAssignedNames(tryStmt->expr.get(), names);
        collectAssignedNames(tryStmt->failBlock.get(),
                             names);
    } else if (const auto* ifStmt =
                   dynamic_cast<const IfStmt*>(stmt)) {
        collectAssignedNames(ifStmt->condition.get(),
                             names);
        collectAssignedNames(ifStmt->thenBlock.get(),
                             names);
        collectAssignedNames(ifStmt->elseBlock.get(),
                             names);
    } else if (const auto* loop =
                   dynamic_cast<const LoopStmt*>(stmt)) {
        collectAssignedNames(loop->condition.get(), names);
        collectAssignedNames(loop->body.get(), names);
    } else if (const auto* scan =
                   dynamic_cast<const ScanStmt*>(stmt)) {
        collectAssignedNames(scan->iterable.get(), names);
        collectAssignedNames(scan->body.get(), names);
    } else if (const auto* scope =
                   dynamic_cast<const ScopeStmt*>(stmt)) {
        collectAssignedNames(scope->body.get(), names);
    } else if (const auto* pick =
                   dynamic_cast<const PickStmt*>(stmt)) {
        collectAssignedNames(pick->value.get(), names);
        for (const auto& branch : pick->branches) {
            collectAssignedNames(branch.body.get(), names);
        }
    } else if (const auto* raw =
                   dynamic_cast<const RawStmt*>(stmt)) {
        collectAssignedNames(raw->body.get(), names);
    }
}

void collectAssignedNames(const Expr* expr,
                          std::set<std::string>& names) {
    if (!expr) {
        return;
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        collectAssignedNames(call->callee.get(), names);
        for (const auto& arg : call->args) {
            collectAssignedNames(arg.get(), names);
        }
    } else if (const auto* closure =
                   dynamic_cast<const ClosureExpr*>(expr)) {
        collectAssignedNames(closure->bodyBlock.get(),
                             names);
        collectAssignedNames(closure->bodyExpr.get(),
                             names);
    } else if (const auto* binary =
                   dynamic_cast<const BinaryExpr*>(expr)) {
        collectAssignedNames(binary->left.get(), names);
        collectAssignedNames(binary->right.get(), names);
    } else if (const auto* unary =
                   dynamic_cast<const UnaryExpr*>(expr)) {
        collectAssignedNames(unary->operand.get(), names);
    } else if (const auto* member =
                   dynamic_cast<const MemberExpr*>(expr)) {
        collectAssignedNames(member->object.get(), names);
    } else if (const auto* index =
                   dynamic_cast<const IndexExpr*>(expr)) {
        collectAssignedNames(index->object.get(), names);
        collectAssignedNames(index->index.get(), names);
    } else if (const auto* borrow =
                   dynamic_cast<const BorrowExpr*>(expr)) {
        collectAssignedNames(borrow->target.get(), names);
    } else if (const auto* tuple =
                   dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            collectAssignedNames(element.get(), names);
        }
    } else if (const auto* array =
                   dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            collectAssignedNames(element.get(), names);
        }
    } else if (const auto* shape =
                   dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const auto& field : shape->fields) {
            collectAssignedNames(field.value.get(), names);
        }
    } else if (const auto* fstring =
                   dynamic_cast<const FStringExpr*>(expr)) {
        for (const auto& part : fstring->parts) {
            collectAssignedNames(part.expr.get(), names);
        }
    } else if (const auto* ifExpr =
                   dynamic_cast<const IfExpr*>(expr)) {
        collectAssignedNames(ifExpr->condition.get(),
                             names);
        collectAssignedNames(ifExpr->thenBlock.get(),
                             names);
        collectAssignedNames(ifExpr->elseBlock.get(),
                             names);
    } else if (const auto* pick =
                   dynamic_cast<const PickExpr*>(expr)) {
        collectAssignedNames(pick->value.get(), names);
        for (const auto& branch : pick->branches) {
            collectAssignedNames(branch.body.get(), names);
        }
    }
}

struct ModuleTable {
    std::vector<DeclInfo> decls;
    std::unordered_map<std::string,
                       std::vector<size_t>>
        freeFns;
    std::unordered_map<std::string,
                       std::vector<size_t>>
        methods;
};

ModuleTable buildModuleTable(const ModuleDecl* module) {
    ModuleTable table;
    if (!module) {
        return table;
    }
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
            table.freeFns[fn->name].push_back(
                table.decls.size());
            table.decls.push_back(std::move(info));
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
                table.methods[impl->typeName + "." +
                              method->name]
                    .push_back(table.decls.size());
                table.decls.push_back(std::move(info));
            }
        }
    }
    return table;
}

struct Walker {
    const ModuleTable& table;
    const DropReplaceContext& context;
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
    // Names assigned anywhere in the body: callable
    // bindings under them are never tracked exactly.
    std::set<std::string> assignedNames;

    // Lexical scopes: name -> alias roots (empty set
    // shadows an outer alias), callable summaries,
    // declared type names for method lookup, and every
    // locally bound name (a local binding shadows an
    // imported function or module of the same name).
    std::vector<std::map<std::string, std::set<size_t>>>
        aliasScopes;
    std::vector<std::map<std::string, CallableInfo>>
        callableScopes;
    std::vector<std::map<std::string, std::string>>
        typeScopes;
    std::vector<std::set<std::string>> boundScopes;

    void pushScope() {
        aliasScopes.emplace_back();
        callableScopes.emplace_back();
        typeScopes.emplace_back();
        boundScopes.emplace_back();
    }
    void popScope() {
        aliasScopes.pop_back();
        callableScopes.pop_back();
        typeScopes.pop_back();
        boundScopes.pop_back();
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

    const CallableInfo* lookupCallable(
        const std::string& name) const {
        for (auto it = callableScopes.rbegin();
             it != callableScopes.rend(); ++it) {
            const auto found = it->find(name);
            if (found != it->end()) {
                return &found->second;
            }
        }
        return nullptr;
    }

    bool isBound(const std::string& name) const {
        for (const auto& scope : boundScopes) {
            if (scope.count(name) != 0) {
                return true;
            }
        }
        return false;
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
        callableScopes.back()[name] = CallableInfo{};
        boundScopes.back().insert(name);
        if (!typeName.empty()) {
            typeScopes.back()[name] = typeName;
        } else {
            typeScopes.back().erase(name);
        }
    }

    void setCallable(const std::string& name,
                     CallableInfo info) {
        if (name.empty() || name == "_") {
            return;
        }
        if (assignedNames.count(name) != 0) {
            info = CallableInfo{};
        }
        callableScopes.back()[name] = std::move(info);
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

    bool anyArgRoots(const CallExpr* call) {
        for (const auto& arg : call->args) {
            if (!aliasRootsOf(arg.get()).empty()) {
                return true;
            }
        }
        return false;
    }

    void markAllArgs(const CallExpr* call) {
        for (const auto& arg : call->args) {
            markRoots(aliasRootsOf(arg.get()), call);
        }
    }

    // Summary of a closure literal: which of its
    // parameters the body may replace whole. The
    // body is walked with closure parameters as
    // roots 0..n-1 in a fresh alias space; captures
    // of outer aliases are not marked here because
    // assigning or forwarding a captured `ref mut`
    // carrier inside a closure is already CAT0114.
    CallableInfo closureInfoOf(
        const ClosureExpr* closure) {
        CallableInfo info;
        info.known = true;
        Walker inner{table, context,
                     [&info](size_t root,
                             const AstNode*) {
                         info.mayReplaceParams.insert(root);
                     },
                     receiverType, typeParams, {}};
        collectAssignedNames(closure->bodyBlock.get(),
                             inner.assignedNames);
        collectAssignedNames(closure->bodyExpr.get(),
                             inner.assignedNames);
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

    // Exact summary of a callable value form: a
    // closure literal, a tracked callable binding, or
    // a direct alias of a local, imported, or
    // module-qualified function. Anything else (a
    // `fn`-valued parameter, a computed or reassigned
    // callee, an unproven import) is unknown.
    CallableInfo callableInfoOf(const Expr* expr) {
        if (const auto* closure =
                dynamic_cast<const ClosureExpr*>(expr)) {
            return closureInfoOf(closure);
        }
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(expr)) {
            if (const CallableInfo* tracked =
                    lookupCallable(ident->name)) {
                return *tracked;
            }
            if (isBound(ident->name)) {
                return {};
            }
            if (const auto found =
                    table.freeFns.find(ident->name);
                found != table.freeFns.end()) {
                CallableInfo info;
                info.known = true;
                for (const size_t index : found->second) {
                    info.mayReplaceParams.insert(
                        table.decls[index]
                            .mayReplace.begin(),
                        table.decls[index]
                            .mayReplace.end());
                }
                return info;
            }
            if (const auto found =
                    context.importedFns.find(ident->name);
                found != context.importedFns.end()) {
                if (!found->second.proven) {
                    return {};
                }
                CallableInfo info;
                info.known = true;
                info.mayReplaceParams =
                    found->second.mayReplace;
                return info;
            }
            if (isBuiltinCalleeName(ident->name) ||
                startsUpper(ident->name)) {
                CallableInfo info;
                info.known = true;
                return info;
            }
            return {};
        }
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(expr)) {
            if (const auto* object =
                    dynamic_cast<const IdentExpr*>(
                        member->object.get())) {
                if (!isBound(object->name)) {
                    const auto module =
                        context.moduleFns.find(
                            object->name);
                    if (module !=
                        context.moduleFns.end()) {
                        const auto item =
                            module->second.find(
                                member->member);
                        if (item !=
                                module->second.end() &&
                            item->second.proven) {
                            CallableInfo info;
                            info.known = true;
                            info.mayReplaceParams =
                                item->second.mayReplace;
                            return info;
                        }
                    }
                }
            }
            return {};
        }
        return {};
    }

    void applyMayReplace(
        const std::set<size_t>& mayReplace,
        size_t paramOffset, const CallExpr* call) {
        for (size_t i = 0; i < call->args.size(); ++i) {
            if (mayReplace.count(i + paramOffset) == 0) {
                continue;
            }
            markRoots(
                aliasRootsOf(call->args[i].get()), call);
        }
    }

    void applySummary(
        const std::vector<size_t>& candidates,
        size_t paramOffset, const CallExpr* call) {
        std::set<size_t> mayReplace;
        for (const size_t index : candidates) {
            mayReplace.insert(
                table.decls[index].mayReplace.begin(),
                table.decls[index].mayReplace.end());
        }
        applyMayReplace(mayReplace, paramOffset, call);
    }

    void applyExternal(
        const DropReplaceExternalSummary& summary,
        size_t paramOffset, const CallExpr* call) {
        if (!summary.proven) {
            markAllArgs(call);
            return;
        }
        applyMayReplace(summary.mayReplace, paramOffset,
                        call);
    }

    void applyCallable(const CallableInfo& info,
                       const CallExpr* call) {
        if (!info.known) {
            markAllArgs(call);
            return;
        }
        applyMayReplace(info.mayReplaceParams, 0, call);
    }

    void walkCall(const CallExpr* call) {
        const Expr* callee = call->callee.get();
        bool handled = false;
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(callee)) {
            if (const CallableInfo* tracked =
                    lookupCallable(ident->name)) {
                applyCallable(*tracked, call);
                handled = true;
            } else if (isBound(ident->name)) {
                // A local `fn`-valued binding or
                // parameter shadows any function of
                // the same name; its value is unknown.
                markAllArgs(call);
                handled = true;
            } else if (const auto found =
                           table.freeFns.find(ident->name);
                       found != table.freeFns.end()) {
                applySummary(found->second, 0, call);
                handled = true;
            } else if (const auto found =
                           context.importedFns.find(
                               ident->name);
                       found !=
                       context.importedFns.end()) {
                applyExternal(found->second, 0, call);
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
            applyCallable(closureInfoOf(closure), call);
            handled = true;
        }
        if (!handled) {
            // An unknown callee (a `fn`-valued or
            // computed callee, a foreign signature)
            // may replace any whole value handed to
            // it.
            markAllArgs(call);
        }
        walkExpr(callee);
        for (const auto& arg : call->args) {
            walkExpr(arg.get());
        }
    }

    bool walkMethodCall(const MemberExpr* member,
                        const CallExpr* call) {
        const Expr* object = member->object.get();
        // Module-qualified function:
        // `helper.sentinel(...)`, where `helper` is
        // the module binding name (alias included)
        // and no local binding shadows it.
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(object)) {
            if (!isBound(ident->name)) {
                const auto module =
                    context.moduleFns.find(ident->name);
                if (module != context.moduleFns.end()) {
                    const auto item = module->second.find(
                        member->member);
                    if (item != module->second.end()) {
                        applyExternal(item->second, 0,
                                      call);
                    } else {
                        markAllArgs(call);
                    }
                    return true;
                }
            }
        }
        // Module-qualified associated method:
        // `helper.Janitor.clean(...)`.
        if (const auto* inner =
                dynamic_cast<const MemberExpr*>(object)) {
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(
                        inner->object.get())) {
                if (!isBound(ident->name)) {
                    const auto module =
                        context.moduleMethods.find(
                            ident->name);
                    if (module !=
                        context.moduleMethods.end()) {
                        const auto item =
                            module->second.find(
                                inner->member + "." +
                                member->member);
                        if (item !=
                                module->second.end() &&
                            item->second.proven) {
                            applyMayReplace(
                                item->second.mayReplace,
                                1, call);
                            return true;
                        }
                        markAllArgs(call);
                        return true;
                    }
                }
            }
        }
        const std::set<size_t> receiverRoots =
            aliasRootsOf(object);
        std::string typeName;
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(object)) {
            typeName = lookupTypeName(ident->name);
            if (typeName.empty() &&
                startsUpper(ident->name)) {
                // Associated call on a type name:
                // `Guard.make(...)`.
                typeName = ident->name;
            }
        }
        if (!typeName.empty()) {
            const std::string key =
                typeName + "." + member->member;
            const auto found = table.methods.find(key);
            if (found != table.methods.end()) {
                std::set<size_t> mayReplace;
                for (const size_t index : found->second) {
                    mayReplace.insert(
                        table.decls[index]
                            .mayReplace.begin(),
                        table.decls[index]
                            .mayReplace.end());
                }
                if (mayReplace.count(0) != 0) {
                    markRoots(receiverRoots, call);
                }
                applySummary(found->second, 1, call);
                return true;
            }
            const auto imported =
                context.importedMethods.find(key);
            if (imported !=
                    context.importedMethods.end() &&
                imported->second.proven) {
                if (imported->second.mayReplace.count(0) !=
                    0) {
                    markRoots(receiverRoots, call);
                }
                applyMayReplace(
                    imported->second.mayReplace, 1, call);
                return true;
            }
        }
        if (isBuiltinMethodName(member->member) &&
            receiverRoots.empty() && !anyArgRoots(call)) {
            return true;
        }
        if (!receiverRoots.empty() &&
            typeParams.count(typeName) == 0 &&
            !typeName.empty() && !anyArgRoots(call)) {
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
        // method, an unproven imported
        // implementation, a computed receiver): the
        // receiver and any whole argument may be
        // replaced.
        markRoots(receiverRoots, call);
        markAllArgs(call);
        return true;
    }

    // An operator on a whole alias dispatches to the
    // operator method (`add`, `equal`, ...): judged
    // by the local or proven imported summary when
    // the receiver type is known, conservative bound
    // dispatch otherwise. Field operands name no
    // root and never mark.
    void walkBinary(const BinaryExpr* binary) {
        static const std::map<std::string, std::string>
            operatorMethods = {
                {"+", "add"}, {"-", "sub"},
                {"*", "mul"}, {"/", "div"},
                {"%", "rem"}, {"==", "equal"},
                {"!=", "equal"}, {"<", "compare"},
                {"<=", "compare"}, {">", "compare"},
                {">=", "compare"},
            };
        const auto method =
            operatorMethods.find(binary->op);
        const std::set<size_t> leftRoots =
            aliasRootsOf(binary->left.get());
        const std::set<size_t> rightRoots =
            aliasRootsOf(binary->right.get());
        if (method != operatorMethods.end() &&
            (!leftRoots.empty() || !rightRoots.empty())) {
            std::string typeName;
            const Expr* left = binary->left.get();
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(left)) {
                left = borrow->target.get();
            }
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(left)) {
                typeName = lookupTypeName(ident->name);
            }
            bool resolved = false;
            if (!typeName.empty() &&
                typeParams.count(typeName) == 0) {
                const std::string key =
                    typeName + "." + method->second;
                const auto found =
                    table.methods.find(key);
                if (found != table.methods.end()) {
                    std::set<size_t> mayReplace;
                    for (const size_t index :
                         found->second) {
                        mayReplace.insert(
                            table.decls[index]
                                .mayReplace.begin(),
                            table.decls[index]
                                .mayReplace.end());
                    }
                    if (mayReplace.count(0) != 0) {
                        markRoots(leftRoots, binary);
                    }
                    if (mayReplace.count(1) != 0) {
                        markRoots(rightRoots, binary);
                    }
                    resolved = true;
                } else {
                    const auto imported =
                        context.importedMethods.find(key);
                    if (imported !=
                            context.importedMethods
                                .end() &&
                        imported->second.proven) {
                        if (imported->second.mayReplace
                                .count(0) != 0) {
                            markRoots(leftRoots, binary);
                        }
                        if (imported->second.mayReplace
                                .count(1) != 0) {
                            markRoots(rightRoots, binary);
                        }
                        resolved = true;
                    }
                }
            }
            if (!resolved) {
                // Scalar operators on a `ref mut`
                // scalar alias and derived equality
                // never replace; a shape receiver
                // with no resolved summary is bound
                // or unproven dispatch. The receiver
                // type name decides: builtin scalar
                // and text types are exact, anything
                // else marks conservatively.
                // Derived equality/ordering on a
                // concrete type has no implementation
                // body to resolve and a `ref` receiver
                // cannot replace whole; an unproven
                // imported implementation of the same
                // name still marks.
                const bool derivedComparison =
                    (method->second == "equal" ||
                     method->second == "compare") &&
                    !typeName.empty() &&
                    typeParams.count(typeName) == 0 &&
                    context.importedMethods.count(
                        typeName + "." + method->second) ==
                        0;
                if (!isScalarTypeName(typeName) &&
                    !derivedComparison) {
                    markRoots(leftRoots, binary);
                    markRoots(rightRoots, binary);
                }
            }
        }
        walkExpr(binary->left.get());
        walkExpr(binary->right.get());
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
            walkBinary(binary);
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
                // A compound assign is numeric-only
                // (CAT0101 on an aggregate), so it
                // mutates a scalar place in place and
                // never replaces a whole aggregate.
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
        if (typeName.empty()) {
            // A carrier copy keeps the source type:
            // `val alias = ref mut self` then
            // `alias.mark()` resolves like `self`.
            const Expr* source = value;
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(
                        source)) {
                source = borrow->target.get();
            }
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(
                        source)) {
                typeName = lookupTypeName(ident->name);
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
        const CallableInfo callable =
            callableInfoOf(value);
        const std::set<size_t> roots =
            aliasRootsOf(value);
        walkExpr(value);
        bindName(binding->name, roots, typeName);
        setCallable(binding->name, callable);
    }
};

void walkDecl(
    const ModuleTable& table,
    const DropReplaceContext& context,
    const DeclInfo& info,
    const std::function<void(size_t, const AstNode*)>&
        mark) {
    Walker walker{table, context, mark,
                  info.receiverType, info.typeParams,
                  {}};
    collectAssignedNames(info.fn->body.get(),
                         walker.assignedNames);
    walker.pushScope();
    for (size_t i = 0; i < info.fn->params.size();
         ++i) {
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
}

void mergeExternal(
    DropReplaceExternalSummary& into,
    const FunctionSignature& signature) {
    if (into.proven && !signature.mayReplaceProven) {
        into.proven = false;
    }
    into.mayReplace.insert(
        signature.mayReplaceParams.begin(),
        signature.mayReplaceParams.end());
}

DropReplaceExternalSummary externalOf(
    const FunctionSignature& signature) {
    DropReplaceExternalSummary summary;
    summary.proven = signature.mayReplaceProven;
    summary.mayReplace = signature.mayReplaceParams;
    return summary;
}

} // namespace

DropReplaceContext dropReplaceContextFromImports(
    const std::vector<ImportedBinding>& bindings) {
    DropReplaceContext context;
    for (const auto& binding : bindings) {
        if (binding.functionSignature.has_value()) {
            auto [it, inserted] =
                context.importedFns.emplace(
                    binding.name,
                    externalOf(
                        *binding.functionSignature));
            if (!inserted) {
                mergeExternal(
                    it->second,
                    *binding.functionSignature);
            }
        }
        for (const auto& [methodName, signature] :
             binding.exportedMethods) {
            const std::string key =
                binding.name + "." + methodName;
            auto [it, inserted] =
                context.importedMethods.emplace(
                    key, externalOf(signature));
            if (!inserted) {
                mergeExternal(it->second, signature);
            }
        }
        for (const auto& exported :
             binding.exportedContractImpls) {
            // A type binding keys by the written
            // (possibly aliased) type name; a contract
            // binding keys by the implementation's
            // target spelling, which matches only when
            // the importer writes that same name.
            const std::string typeName =
                (binding.kind == SymbolKind::Shape ||
                 binding.kind == SymbolKind::Choice)
                    ? binding.name
                    : exported.impl.targetName;
            for (const auto& [methodName, signature] :
                 exported.methods) {
                const std::string key =
                    typeName + "." + methodName;
                auto [it, inserted] =
                    context.importedMethods.emplace(
                        key, externalOf(signature));
                if (!inserted) {
                    mergeExternal(it->second, signature);
                }
            }
        }
        if (binding.moduleInfo) {
            for (const auto& [itemName, item] :
                 binding.moduleInfo->exportedItems) {
                if (item.functionSignature.has_value()) {
                    auto [it, inserted] =
                        context.moduleFns[binding.name]
                            .emplace(
                                itemName,
                                externalOf(
                                    *item
                                         .functionSignature));
                    if (!inserted) {
                        mergeExternal(
                            it->second,
                            *item.functionSignature);
                    }
                }
                for (const auto& [methodName,
                                  signature] :
                     item.exportedMethods) {
                    auto [it, inserted] =
                        context.moduleMethods[binding.name]
                            .emplace(itemName + "." +
                                         methodName,
                                     externalOf(signature));
                    if (!inserted) {
                        mergeExternal(it->second,
                                      signature);
                    }
                }
                for (const auto& exported :
                     item.exportedContractImpls) {
                    for (const auto& [methodName,
                                      signature] :
                         exported.methods) {
                        const std::string key =
                            itemName + "." + methodName;
                        auto [it, inserted] =
                            context
                                .moduleMethods[binding
                                                   .name]
                                .emplace(
                                    key,
                                    externalOf(signature));
                        if (!inserted) {
                            mergeExternal(it->second,
                                          signature);
                        }
                    }
                }
            }
        }
    }
    return context;
}

DropReplaceSummaries computeDropReplaceSummaries(
    const ModuleDecl* module,
    const DropReplaceContext& context) {
    ModuleTable table = buildModuleTable(module);
    // Least fixpoint over every body in the module:
    // recursive and forward-referenced helpers, and
    // helpers forwarding to proven imported summaries,
    // contribute exactly the parameters their own
    // bodies may replace.
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& info : table.decls) {
            walkDecl(table, context, info,
                     [&](size_t root,
                         const AstNode*) {
                         if (info.mayReplace
                                 .insert(root)
                                 .second) {
                             changed = true;
                         }
                     });
        }
    }
    DropReplaceSummaries summaries;
    for (const auto& info : table.decls) {
        summaries.byDecl[info.fn] = info.mayReplace;
    }
    return summaries;
}

void forEachDropWholeReplaceSite(
    const ModuleDecl* module,
    const DropReplaceContext& context,
    const DropReplaceSummaries& summaries,
    const std::function<void(const AstNode*)>& report) {
    ModuleTable table = buildModuleTable(module);
    for (auto& info : table.decls) {
        const auto found = summaries.byDecl.find(info.fn);
        if (found != summaries.byDecl.end()) {
            info.mayReplace = found->second;
        }
    }
    for (const auto& info : table.decls) {
        if (!info.isDrop) {
            continue;
        }
        std::set<const AstNode*> reported;
        walkDecl(
            table, context, info,
            [&](size_t root, const AstNode* site) {
                if (root != 0 || !site ||
                    !reported.insert(site).second) {
                    return;
                }
                // The direct `self = ...` statement
                // is reported by sema_statements.cpp
                // with this same diagnostic; do not
                // restate it.
                if (const auto* assign =
                        dynamic_cast<const AssignStmt*>(
                            site)) {
                    if (const auto* ident =
                            dynamic_cast<
                                const IdentExpr*>(
                                assign->target.get());
                        ident &&
                        ident->name == "self" &&
                        assign->op == "=") {
                        return;
                    }
                }
                report(site);
            });
    }
}

} // namespace claw::frontend
