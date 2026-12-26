#include "claw_driver/driver_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/driver_dead_code_diverge.h"
#include "claw_driver/workspace/workspace.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Dead-code analysis (CAT0301). Deliberately conservative: every
// diagnostic here is provable from the AST alone, with no type or
// value information beyond literal Bool conditions. Anything that
// needs semantic knowledge is left out rather than guessed:
//
//   * statements after an unconditional return/stop/skip, after an
//     if/else or pick whose every branch leaves the block, or after
//     a `loop`/`loop true` with no `stop` that targets it;
//   * the dead branch of `if true` / `if false` (and `not` of a
//     literal) and the body of `loop false`;
//   * local `val`/`var` bindings that are never read (a plain `=`
//     assignment is a write, not a read; compound assignment reads);
//   * parameters (except `self`), closure parameters, scan
//     item/index bindings, pick/tuple pattern bindings, and try
//     success/failure bindings that are never read;
//   * private top-level functions unreachable from `main`, `share`
//     functions, methods, contract methods, or reachable statics;
//   * private inherent methods (and associated functions)
//     unreachable the same way. A private method can only be
//     called from its own module -- cross-module calls, operator
//     dispatch, and bound-generic dispatch to a non-shared method
//     are all rejected by semantic analysis -- so every possible
//     caller is in this module. Uses are name-based (any `.name`
//     member access counts, whatever the receiver type), and a
//     binary operator counts as a use of its operator method
//     (`add`/`sub`/`mul`/`div`/`equal`/`compare`), so both can
//     only over-approximate use;
//   * imports whose local name is never used in the module (see
//     driver_dead_code_imports.cpp for the false-positive guards);
//   * private shapes, choices, contracts, and statics that no
//     reachable code references, plus a never-read private field
//     of a private shape and a never-constructed variant of a
//     private choice (see driver_dead_code_decls.cpp for the
//     reachability graph and its false-positive guards).
//
// Not covered, on purpose: contract methods (dispatch can arrive
// through a generic bound, an operator, an f-string `Show`, or
// another module importing the shared shape and contract, none of
// which is visible as a call in this module), `share` methods
// (entry points for other modules), duplicate or covered pick
// branches (semantic analysis already
// rejects those as errors in
// every profile), constant conditions beyond Bool literals, and
// anything inside `raw` blocks beyond counting name uses there.
// `share`, `main`, body-less (foreign/contract) declarations, and
// the '_' binding are never reported.

namespace claw::driver {

using namespace driver_detail;
using namespace claw::frontend;

namespace {

struct BindingInfo {
    std::string name;
    // What the diagnostic calls this binding ("variable",
    // "parameter", "scan binding", ...).
    std::string kind = "variable";
    SourceSpan span;
    bool reportable = false;
    bool used = false;
    // Declared `var x: T` / `val x: T` with no initializer
    // (ratified design decision, 2026-12-22): legal, but it must be assigned before any
    // use, and a binding that is never assigned at all earns
    // its own warning instead of the generic unused one.
    bool declaredUninitialized = false;
    bool everAssigned = false;
    // A borrow binding (`val alias: ref mut T = ref mut x`, or a
    // slot carrier from `get_mut`/`try_get_mut`) is used by an
    // assignment through it, unlike a plain variable: writing
    // the slot is the use, even if nothing reads it back here.
    bool isBorrow = false;
    // Bound from `try_get_mut(...)`: its `Ok` payload (via pick
    // or try) is a slot carrier, so that payload binding is a
    // borrow binding too.
    bool isTryGetMutResult = false;
};

// The member name of a method call (`arena.get_mut(id)` ->
// "get_mut"), or empty. The receiver type is not known at this
// stage; the Arena/Pool access names are distinctive enough
// that treating them as slot carriers only over-approximates
// use, the same trade the member-use tracking already makes.
std::string memberCallName(const Expr* expr) {
    const auto* call = dynamic_cast<const CallExpr*>(expr);
    const auto* callee =
        call ? dynamic_cast<const MemberExpr*>(call->callee.get()) : nullptr;
    return callee ? callee->member : std::string{};
}

std::string plainCallName(const Expr* expr) {
    const auto* call = dynamic_cast<const CallExpr*>(expr);
    const auto* callee =
        call ? dynamic_cast<const IdentExpr*>(call->callee.get())
             : nullptr;
    return callee ? callee->name : std::string{};
}

// A declared return type that hands back a mutable-borrow
// carrier: `Maybe[ref mut T]` / `Result[ref mut T, E]` (the
// get_mut/try_get_mut shapes, including a user wrapper --
// generic or not -- returning one), or a plain `ref mut T`.
// Writing through the payload/handle is the use of such a
// binding; dead-code analysis is AST-only, so the declared
// return type is the proof it has. Names are collected
// across every loaded unit (a `share` wrapper in another
// module counts, under its import alias too); a same-named
// unrelated callable only over-approximates use.
bool returnsRefMutCarrierChoice(const TypeNode* type) {
    return type && (type->name == "Maybe" || type->name == "Result") &&
           !type->params.empty() &&
           type->params.front()->viewKind == "ref mut";
}

bool returnsRefMut(const TypeNode* type) {
    return type && type->viewKind == "ref mut";
}

struct CarrierReturnNames {
    std::set<std::string> carrierChoice;
    std::set<std::string> refMut;
};

void noteCarrierReturn(CarrierReturnNames& names, const FnDecl& fn) {
    if (returnsRefMutCarrierChoice(fn.returnType.get())) {
        names.carrierChoice.insert(fn.name);
    }
    if (returnsRefMut(fn.returnType.get())) {
        names.refMut.insert(fn.name);
    }
}

void collectCarrierReturnNames(const ModuleDecl& module,
                               CarrierReturnNames& names) {
    for (const auto& decl : module.declarations) {
        if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            noteCarrierReturn(names, *fn);
        } else if (const auto* impl =
                       dynamic_cast<const ImplementsDecl*>(decl.get())) {
            for (const auto& method : impl->methods) {
                if (method) noteCarrierReturn(names, *method);
            }
        } else if (const auto* contract =
                       dynamic_cast<const ContractDecl*>(decl.get())) {
            for (const auto& method : contract->methods) {
                if (method) noteCarrierReturn(names, *method);
            }
        }
    }
    // Import aliases of carrier-returning names keep the
    // property under the local spelling.
    for (const ImportDecl& import : module.imports) {
        for (const ImportItem& item : import.items) {
            if (item.alias.empty()) continue;
            if (names.carrierChoice.count(item.name)) {
                names.carrierChoice.insert(item.alias);
            }
            if (names.refMut.count(item.name)) {
                names.refMut.insert(item.alias);
            }
        }
    }
}

bool exprIsBorrow(const Expr* expr) {
    if (dynamic_cast<const BorrowExpr*>(expr)) return true;
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        auto blockTailIsBorrow = [](const BlockStmt* block) {
            if (!block || block->statements.empty()) return false;
            const auto* tail =
                dynamic_cast<const ExprStmt*>(block->statements.back().get());
            return tail && exprIsBorrow(tail->expr.get());
        };
        return blockTailIsBorrow(ifExpr->thenBlock.get()) ||
               blockTailIsBorrow(ifExpr->elseBlock.get());
    }
    return false;
}

class UnitAnalyzer {
public:
    UnitAnalyzer(std::string path, CarrierReturnNames carrierNames)
        : path_(std::move(path)),
          carrierNames_(std::move(carrierNames)) {}

    std::vector<Diagnostic> run(const ModuleDecl& module) {
        // One reachability graph for private top-level functions
        // and private inherent methods: a callable called only
        // from dead code is itself dead, whichever kind it is.
        struct CallableWork {
            const FnDecl* fn = nullptr;
            // The `implements` target for a method; empty for a
            // top-level function.
            std::string typeName;
            // A static initializer joins the graph as a node of
            // its own (reported by driver_dead_code_decls.cpp):
            // what it references is only alive when the static
            // itself is reachable.
            std::string staticName;
            bool isMethod = false;
            bool root = false;
            bool reportable = false;
            std::set<std::string> identUses;
            std::set<std::string> memberUses;
        };
        std::vector<CallableWork> callables;
        std::set<std::string> rootIdentUses;
        std::set<std::string> rootMemberUses;
        // `share shape` names declared here: only on those can a
        // method be exported with `share fn`, so only there does
        // the hint offer it.
        std::set<std::string> sharedShapeNames;

        for (const auto& decl : module.declarations) {
            if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
                for (const auto& variant : choice->variants) {
                    variantNames_.insert(variant.tag);
                }
            } else if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
                if (shape->isShared) sharedShapeNames.insert(shape->name);
            }
        }
        auto walkCallable = [&](CallableWork& work) {
            if (!work.fn->body) return;
            currentUses_ = &work.identUses;
            currentMemberUses_ = &work.memberUses;
            walkFunction(*work.fn);
            currentUses_ = nullptr;
            currentMemberUses_ = nullptr;
        };
        auto walkRoot = [&](const FnDecl& fn) {
            if (!fn.body) return;
            currentUses_ = &rootIdentUses;
            currentMemberUses_ = &rootMemberUses;
            walkFunction(fn);
            currentUses_ = nullptr;
            currentMemberUses_ = nullptr;
        };
        for (const auto& decl : module.declarations) {
            if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
                CallableWork work;
                work.fn = fn;
                // `@test` functions are entry points for a test
                // runner, so being uncalled is their normal state.
                // Body-less declarations are foreign signatures.
                work.root = fn->isShared || fn->name == "main" || !fn->body ||
                    fn->hasAnnotation("test");
                work.reportable = !work.root && !fn->name.empty() &&
                    fn->name.front() != '_';
                walkCallable(work);
                callables.push_back(std::move(work));
            } else if (const auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get())) {
                // Contract methods are never reported: dispatch can
                // reach them through a generic bound, an operator,
                // an f-string `Show`, or another module, with no
                // call written in this module. They are roots, as
                // are `share` methods (entry points for other
                // modules). A private inherent method has none of
                // those paths -- each is rejected for a non-shared
                // method -- so it joins the graph as a node.
                const bool contractImpl = impl->contractName.has_value();
                for (const auto& method : impl->methods) {
                    if (!method || !method->body) continue;
                    CallableWork work;
                    work.fn = method.get();
                    work.typeName = impl->typeName;
                    work.isMethod = true;
                    work.root = contractImpl || method->isShared;
                    work.reportable = !work.root && !method->name.empty() &&
                        method->name.front() != '_';
                    walkCallable(work);
                    callables.push_back(std::move(work));
                }
            } else if (const auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
                // A contract declares signatures only today; if a
                // default body ever exists, dispatch reaches it
                // through every implementing type, so it is a root.
                for (const auto& method : contract->methods) {
                    if (method) walkRoot(*method);
                }
            } else if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
                CallableWork work;
                work.staticName = stat->name;
                work.root = stat->isShared;
                currentUses_ = &work.identUses;
                currentMemberUses_ = &work.memberUses;
                walkExpr(stat->init.get());
                currentUses_ = nullptr;
                currentMemberUses_ = nullptr;
                flushBindings();
                callables.push_back(std::move(work));
            }
        }

        // Reachability: name-based edges can only over-approximate
        // use (a shadowing local, or a `.name` member access on an
        // unrelated receiver, counts as a use), never invent a
        // false positive.
        std::unordered_map<std::string, size_t> fnByName;
        std::unordered_map<std::string, size_t> staticByName;
        std::unordered_map<std::string, std::vector<size_t>> methodsByName;
        for (size_t i = 0; i < callables.size(); ++i) {
            if (!callables[i].staticName.empty()) {
                staticByName.emplace(callables[i].staticName, i);
            } else if (callables[i].isMethod) {
                methodsByName[callables[i].fn->name].push_back(i);
            } else {
                fnByName.emplace(callables[i].fn->name, i);
            }
        }
        std::vector<bool> reachable(callables.size(), false);
        std::vector<size_t> worklist;
        auto markIndex = [&](size_t index) {
            if (!reachable[index]) {
                reachable[index] = true;
                worklist.push_back(index);
            }
        };
        auto markUsed = [&](const std::set<std::string>& identUses,
                            const std::set<std::string>& memberUses) {
            for (const auto& name : identUses) {
                const auto it = fnByName.find(name);
                if (it != fnByName.end()) markIndex(it->second);
                const auto stat = staticByName.find(name);
                if (stat != staticByName.end()) markIndex(stat->second);
            }
            for (const auto& name : memberUses) {
                const auto it = methodsByName.find(name);
                if (it != methodsByName.end()) {
                    for (const size_t index : it->second) markIndex(index);
                }
            }
        };
        markUsed(rootIdentUses, rootMemberUses);
        for (size_t i = 0; i < callables.size(); ++i) {
            if (callables[i].root) markIndex(i);
        }
        while (!worklist.empty()) {
            const size_t index = worklist.back();
            worklist.pop_back();
            markUsed(callables[index].identUses, callables[index].memberUses);
        }
        for (size_t i = 0; i < callables.size(); ++i) {
            const CallableWork& work = callables[i];
            if (reachable[i] || !work.reportable) continue;
            const FnDecl* fn = work.fn;
            if (!work.isMethod) {
                report(spanOr(fn->nameSpan, fn->span),
                       "unused private function '" + fn->name +
                           "': it is not reachable from 'main', a 'share' function, "
                           "or any other entry point in this module. Hint: remove it, "
                           "call it from reachable code, or mark it 'share' if other "
                           "modules should use it.");
                continue;
            }
            const bool hasSelf = std::any_of(
                fn->params.begin(), fn->params.end(),
                [](const FnParam& param) { return param.isSelf; });
            std::string hint = "Hint: remove it, or call it from reachable code";
            if (sharedShapeNames.count(work.typeName) != 0) {
                hint = "Hint: remove it, call it from reachable code, or mark "
                       "it 'share' if other modules should use it";
            }
            report(spanOr(fn->nameSpan, fn->span),
                   std::string("unused private ") +
                       (hasSelf ? "method '" : "associated function '") + fn->name +
                       "' on '" + work.typeName +
                       "': it is not reachable from 'main', a 'share' function "
                       "or method, or any other entry point in this module. " +
                       hint + ".");
        }

        std::sort(diagnostics_.begin(), diagnostics_.end(),
                  [](const Diagnostic& a, const Diagnostic& b) {
                      if (a.span.line != b.span.line) return a.span.line < b.span.line;
                      if (a.span.column != b.span.column) return a.span.column < b.span.column;
                      return a.message < b.message;
                  });
        return std::move(diagnostics_);
    }

private:
    void report(SourceSpan span, std::string message) {
        if (suppress_ > 0) return;
        Diagnostic diagnostic;
        diagnostic.severity = DiagnosticSeverity::Warning;
        diagnostic.stage = "dead-code";
        diagnostic.message = std::move(message);
        diagnostic.span = span;
        diagnostic.path = path_;
        diagnostics_.push_back(std::move(diagnostic));
    }

    void define(const std::string& name, SourceSpan span, bool reportable,
                bool isBorrow = false, std::string kind = "variable",
                bool declaredUninitialized = false,
                bool isTryGetMutResult = false) {
        if (name.empty() || scopes_.empty()) return;
        auto info = std::make_unique<BindingInfo>();
        info->name = name;
        info->kind = std::move(kind);
        info->span = span;
        info->isBorrow = isBorrow;
        info->isTryGetMutResult = isTryGetMutResult;
        info->declaredUninitialized = declaredUninitialized;
        info->reportable = reportable && suppress_ == 0 &&
            name.front() != '_';
        scopes_.back().push_back(info.get());
        bindings_.push_back(std::move(info));
    }

    // `definite` is false for a pick branch's top-level pattern: a
    // bare name there may be a choice variant tag (`None { ... }`)
    // rather than a binding, and the AST alone cannot tell which
    // (this analysis runs before semantic analysis rewrites tags).
    // Nested payload/tuple elements are real bindings, except a
    // capitalized name (a builtin variant tag like `None`; binding
    // names are lowercase) or a name matching a variant declared in
    // this module (tags may be lowercase, e.g. `left`).
    void definePattern(const PickPattern* pattern, bool definite = false,
                       bool payloadIsBorrow = false) {
        if (!pattern) return;
        if (pattern->kind == PickPatternKind::Binding) {
            const bool looksLikeBinding = definite && !pattern->name.empty() &&
                pattern->name.front() >= 'a' && pattern->name.front() <= 'z' &&
                variantNames_.count(pattern->name) == 0;
            define(pattern->name, pattern->span, looksLikeBinding,
                   payloadIsBorrow, "pattern binding");
        }
        // `pick arena.try_get_mut(id) { Ok(cell) { cell = v } }`
        // and `pick table.get_mut(ref key) { Some(cell) {
        // cell = v } }`: the payload is the slot/value carrier,
        // so writing through it is its use.
        const bool elementIsBorrow =
            payloadIsBorrow &&
            (pattern->name == "Ok" || pattern->name == "Some");
        for (const auto& element : pattern->elements) {
            definePattern(element.get(), true, elementIsBorrow);
        }
    }

    // True when `expr` yields a `ref mut` carrier whose write
    // is a use: an explicit borrow, a `get_mut` slot carrier,
    // a copy of another carrier binding, or an if whose tails
    // are carriers.
    bool initializerIsBorrow(const Expr* expr) {
        if (!expr) return false;
        if (exprIsBorrow(expr)) return true;
        if (memberCallName(expr) == "get_mut") return true;
        if (carrierNames_.refMut.count(plainCallName(expr)) ||
            carrierNames_.refMut.count(memberCallName(expr))) {
            return true;
        }
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            const BindingInfo* source = resolve(ident->name);
            return source && source->isBorrow;
        }
        if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            auto blockTailIsBorrow = [this](const BlockStmt* block) {
                if (!block || block->statements.empty()) return false;
                const auto* tail =
                    dynamic_cast<const ExprStmt*>(block->statements.back().get());
                return tail && initializerIsBorrow(tail->expr.get());
            };
            return blockTailIsBorrow(ifExpr->thenBlock.get()) ||
                   blockTailIsBorrow(ifExpr->elseBlock.get());
        }
        return false;
    }

    // True when `expr` is (or names) a mutable-borrow carrier
    // result: `try_get_mut` (Result[ref mut T, ArenaError]),
    // `Map.get_mut` (Maybe[ref mut V], 2026-12-26), or any
    // declared wrapper returning that shape (generic
    // included), whose payload binding is written through,
    // not read. The wrapper form used to earn a false
    // CAT0301 on a write-only payload binding, which release
    // then rejected (integration batch 32 audit P2-2).
    bool isTryGetMutResult(const Expr* expr) {
        if (!expr) return false;
        const std::string member = memberCallName(expr);
        if (member == "try_get_mut" || member == "get_mut") return true;
        if (carrierNames_.carrierChoice.count(plainCallName(expr)) ||
            carrierNames_.carrierChoice.count(member)) {
            return true;
        }
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            const BindingInfo* source = resolve(ident->name);
            return source && source->isTryGetMutResult;
        }
        return false;
    }

    // Marks the innermost binding of `name` used; returns it, if any.
    BindingInfo* resolve(const std::string& name) {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            for (auto binding = scope->rbegin(); binding != scope->rend(); ++binding) {
                if ((*binding)->name == name) return *binding;
            }
        }
        return nullptr;
    }

    void useName(const std::string& name) {
        if (currentUses_) currentUses_->insert(name);
        if (BindingInfo* binding = resolve(name)) binding->used = true;
    }

    // A `.name` member access may call the private method `name`
    // (the receiver type is not known here, so every method with
    // that name counts as used), and a binary operator may
    // dispatch to its operator method the same way. Both only
    // over-approximate use.
    void useMember(const std::string& name) {
        if (currentMemberUses_) currentMemberUses_->insert(name);
    }

    // The operator-method name a binary operator dispatches to,
    // mirroring semantic analysis; empty when the operator never
    // dispatches (`%`, bitwise, `and`/`or`, ranges, `in`).
    static std::string operatorMethodName(const std::string& op) {
        if (op == "+") return "add";
        if (op == "-") return "sub";
        if (op == "*") return "mul";
        if (op == "/") return "div";
        if (op == "==" || op == "!=") return "equal";
        if (op == "<" || op == ">" || op == "<=" || op == ">=") {
            return "compare";
        }
        return "";
    }

    // True when `expr` could be a value whose type carries an
    // operator method. Scalar literals, text, tuples, arrays,
    // closures, and f-strings cannot, so an operator on one of
    // those does not keep a same-named private method alive.
    static bool couldDispatchOperator(const Expr* expr) {
        return expr && !dynamic_cast<const IntExpr*>(expr) &&
            !dynamic_cast<const FloatExpr*>(expr) &&
            !dynamic_cast<const BoolExpr*>(expr) &&
            !dynamic_cast<const CharExpr*>(expr) &&
            !dynamic_cast<const StringExpr*>(expr) &&
            !dynamic_cast<const TupleExpr*>(expr) &&
            !dynamic_cast<const ArrayExpr*>(expr) &&
            !dynamic_cast<const ClosureExpr*>(expr) &&
            !dynamic_cast<const FStringExpr*>(expr);
    }

    void walkFunction(const FnDecl& fn) {
        scopes_.emplace_back();
        for (const auto& param : fn.params) {
            // `self` is the receiver the method was called on, not a
            // value the author chose to bind; every other parameter
            // can be renamed to exactly '_' when intentional
            // (underscore-prefixed names are not legal Cat).
            define(param.name, param.span, !param.isSelf,
                   param.type && !param.type->viewKind.empty(),
                   "parameter");
        }
        walkBlock(fn.body.get());
        scopes_.pop_back();
        flushBindings();
    }

    void flushBindings() {
        for (const auto& binding : bindings_) {
            if (binding->reportable && !binding->used &&
                binding->declaredUninitialized && !binding->everAssigned) {
                // Declared without an initializer and never
                // assigned anywhere: the specific warning the author
                // asked for (2026-12-22), in place of the generic
                // unused one. A use would already be an
                // uninitialized-value error, so this only fires
                // when nothing reads it either.
                report(binding->span,
                       "variable '" + binding->name +
                           "' is declared without an initializer and is "
                           "never assigned. Hint: assign it a value before "
                           "using it, give it an initializer, or delete "
                           "the declaration.");
            } else if (binding->reportable && !binding->used) {
                std::string fix;
                if (binding->kind == "parameter") {
                    fix = "use the value, rename it to exactly '_' if it "
                          "is intentionally unused, or remove the "
                          "parameter and update its callers";
                } else if (binding->kind == "variable") {
                    fix = "remove the binding, use the value, or rename "
                          "it to exactly '_' if it is intentionally "
                          "unused";
                } else {
                    fix = "use the value, or rename it to exactly '_' "
                          "if it is intentionally unused";
                }
                report(binding->span,
                       "unused " + binding->kind + " '" + binding->name +
                           "': its value is never read. Hint: " + fix + ".");
            }
            binding->reportable = false; // reported once, per function
        }
    }

    void walkBlock(const BlockStmt* block) {
        if (!block) return;
        scopes_.emplace_back();
        const Stmt* diverger = nullptr;
        for (const auto& stmt : block->statements) {
            if (diverger) {
                reportUnreachable(stmt.get(), diverger);
                break; // one diagnostic per dead tail, no cascade
            }
            walkStmt(stmt.get());
            if (stmtDiverges(stmt.get())) diverger = stmt.get();
        }
        scopes_.pop_back();
    }

    void reportUnreachable(const Stmt* stmt, const Stmt* diverger) {
        std::string cause = "every path through the code above it leaves this block";
        std::string fix = "remove this statement, or change the code above it "
                          "if this statement was meant to run";
        if (dynamic_cast<const ReturnStmt*>(diverger)) {
            cause = "the 'return' above it always leaves the function";
            fix = "remove this statement, or move it above the 'return' "
                  "if it was meant to run";
        } else if (dynamic_cast<const StopStmt*>(diverger)) {
            cause = "the 'stop' above it always leaves the loop";
            fix = "remove this statement, or move it above the 'stop' "
                  "if it was meant to run";
        } else if (dynamic_cast<const SkipStmt*>(diverger)) {
            cause = "the 'skip' above it always moves to the next iteration";
            fix = "remove this statement, or move it above the 'skip' "
                  "if it was meant to run";
        }
        report(stmt->span,
               "unreachable code: this statement can never run because " + cause +
                   ". Hint: " + fix + ".");
    }

    void walkBranch(const BlockStmt* block, bool dead, const std::string& message) {
        if (!block) return;
        if (dead) {
            if (!block->statements.empty()) report(block->span, message);
            return; // do not analyze (or count uses in) dead branches
        }
        walkBlock(block);
    }

    void walkIf(const Expr* condition, const BlockStmt* thenBlock,
                const BlockStmt* elseBlock) {
        walkExpr(condition);
        const auto literal = literalBool(condition);
        walkBranch(thenBlock, literal == std::optional<bool>(false),
                   "unreachable code: this branch can never run because the "
                   "condition above is always false. Hint: remove this branch, "
                   "or change the condition if both paths were meant to run.");
        walkBranch(elseBlock, literal == std::optional<bool>(true),
                   "unreachable code: this 'else' branch can never run because "
                   "the condition above is always true. Hint: remove the 'else' "
                   "branch, or change the condition if both paths were meant "
                   "to run.");
    }

    void walkPickBranches(const std::vector<PickBranch>& branches,
                          bool scrutineeIsTryGetMut = false) {
        for (const auto& branch : branches) {
            scopes_.emplace_back();
            definePattern(branch.pattern.get(), false,
                          scrutineeIsTryGetMut);
            walkBlock(branch.body.get());
            scopes_.pop_back();
        }
    }

    void walkStmt(const Stmt* stmt) {
        if (!stmt) return;
        if (const auto* block = dynamic_cast<const BlockStmt*>(stmt)) {
            walkBlock(block);
        } else if (const auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
            walkExpr(exprStmt->expr.get());
        } else if (const auto* ret = dynamic_cast<const ReturnStmt*>(stmt)) {
            walkExpr(ret->value.get());
        } else if (const auto* assign = dynamic_cast<const AssignStmt*>(stmt)) {
            walkExpr(assign->value.get());
            if (const auto* ident = dynamic_cast<const IdentExpr*>(assign->target.get())) {
                // A plain '=' to a plain variable is a write, not a
                // read; compound assignment ('+=', ...) reads it
                // first, and assigning through a borrow binding
                // (`alias = true` where alias is `ref mut Bool`)
                // reads the borrow itself.
                BindingInfo* binding = resolve(ident->name);
                if (binding && assign->op == "=") {
                    binding->everAssigned = true;
                }
                if (assign->op != "=" || (binding && binding->isBorrow)) {
                    useName(ident->name);
                }
            } else {
                walkExpr(assign->target.get());
            }
        } else if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
            walkExpr(binding->value.get());
            if (binding->tuplePattern) {
                definePattern(binding->tuplePattern.get());
            } else {
                // An initializer that always leaves the block never
                // produces a value to read; the unreachable-code
                // diagnostic for what follows is the one to fix.
                define(binding->name, spanOr(binding->nameSpan, binding->span),
                       !exprDiverges(binding->value.get()),
                       initializerIsBorrow(binding->value.get()) ||
                           (binding->type && !binding->type->viewKind.empty()),
                       "variable",
                       !binding->value,
                       isTryGetMutResult(binding->value.get()));
            }
        } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
            const bool tryGetMut = isTryGetMutResult(tryStmt->expr.get());
            walkExpr(tryStmt->expr.get());
            if (tryStmt->failBlock) {
                scopes_.emplace_back();
                define(tryStmt->failName, spanOr(tryStmt->failNameSpan, tryStmt->span), true, false,
                       "try failure binding");
                walkBlock(tryStmt->failBlock.get());
                scopes_.pop_back();
            }
            define(tryStmt->name, spanOr(tryStmt->nameSpan, tryStmt->span), true,
                   tryGetMut, "try binding");
        } else if (const auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
            walkIf(ifStmt->condition.get(), ifStmt->thenBlock.get(),
                   ifStmt->elseBlock.get());
        } else if (const auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
            walkExpr(loop->condition.get());
            walkBranch(loop->body.get(),
                       literalBool(loop->condition.get()) ==
                           std::optional<bool>(false),
                       "unreachable code: this loop body can never run because "
                       "the condition is always false. Hint: remove the loop, "
                       "or change the condition if the body was meant to run.");
        } else if (const auto* scan = dynamic_cast<const ScanStmt*>(stmt)) {
            walkExpr(scan->iterable.get());
            scopes_.emplace_back();
            define(scan->itemName, spanOr(scan->itemSpan, scan->span), true, false,
                   "scan binding");
            define(scan->indexName, spanOr(scan->indexSpan, scan->span), true, false,
                   "scan index binding");
            walkBlock(scan->body.get());
            scopes_.pop_back();
        } else if (const auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
            walkBlock(scope->body.get());
        } else if (const auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
            const bool tryGetMut = isTryGetMutResult(pick->value.get());
            walkExpr(pick->value.get());
            walkPickBranches(pick->branches, tryGetMut);
        } else if (const auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
            ++suppress_;
            walkBlock(raw->body.get());
            --suppress_;
        }
    }

    void walkExpr(const Expr* expr) {
        if (!expr) return;
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            useName(ident->name);
        } else if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
            walkExpr(binary->left.get());
            if (binary->op != "is") {
                // The variant tag after `is` is not a name use.
                walkExpr(binary->right.get());
                const std::string opMethod = operatorMethodName(binary->op);
                if (!opMethod.empty() &&
                    couldDispatchOperator(binary->left.get())) {
                    useMember(opMethod);
                }
            }
        } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
            walkExpr(unary->operand.get());
        } else if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            walkExpr(call->callee.get());
            for (const auto& arg : call->args) walkExpr(arg.get());
        } else if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            useMember(member->member);
            walkExpr(member->object.get());
        } else if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
            walkExpr(index->object.get());
            walkExpr(index->index.get());
        } else if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
            walkExpr(borrow->target.get());
        } else if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
            for (const auto& element : tuple->elements) walkExpr(element.get());
        } else if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
            for (const auto& element : array->elements) walkExpr(element.get());
        } else if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
            for (const auto& field : shape->fields) walkExpr(field.value.get());
        } else if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            walkIf(ifExpr->condition.get(), ifExpr->thenBlock.get(),
                   ifExpr->elseBlock.get());
        } else if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
            const bool tryGetMut = isTryGetMutResult(pick->value.get());
            walkExpr(pick->value.get());
            walkPickBranches(pick->branches, tryGetMut);
        } else if (const auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
            scopes_.emplace_back();
            for (const auto& param : closure->params) {
                define(param.name, param.span, true, false,
                       "closure parameter");
            }
            walkExpr(closure->bodyExpr.get());
            if (closure->bodyBlock) walkBlock(closure->bodyBlock.get());
            scopes_.pop_back();
        } else if (const auto* fstring = dynamic_cast<const FStringExpr*>(expr)) {
            for (const auto& part : fstring->parts) walkExpr(part.expr.get());
        }
    }

    std::string path_;
    std::vector<Diagnostic> diagnostics_;
    std::vector<std::unique_ptr<BindingInfo>> bindings_;
    std::vector<std::vector<BindingInfo*>> scopes_;
    std::set<std::string> variantNames_;
    CarrierReturnNames carrierNames_;
    std::set<std::string>* currentUses_ = nullptr;
    std::set<std::string>* currentMemberUses_ = nullptr;
    int suppress_ = 0;
};

} // namespace

namespace driver_detail {

std::vector<Diagnostic> collectDeadCodeWarnings(
    const claw::workspace::LoadedProject& project) {
    CarrierReturnNames carrierNames;
    for (const auto& unit : project.units) {
        if (unit.ast) collectCarrierReturnNames(*unit.ast, carrierNames);
    }
    std::vector<Diagnostic> warnings;
    for (const auto& unit : project.units) {
        if (!unit.ast) continue;
        UnitAnalyzer analyzer(unit.path.string(), carrierNames);
        auto unitWarnings = analyzer.run(*unit.ast);
        auto declWarnings = collectDeadDeclWarnings(unit);
        unitWarnings.insert(unitWarnings.end(),
                            std::make_move_iterator(declWarnings.begin()),
                            std::make_move_iterator(declWarnings.end()));
        auto importWarnings = collectUnusedImportWarnings(unit);
        unitWarnings.insert(unitWarnings.end(),
                            std::make_move_iterator(importWarnings.begin()),
                            std::make_move_iterator(importWarnings.end()));
        std::sort(unitWarnings.begin(), unitWarnings.end(),
                  [](const Diagnostic& a, const Diagnostic& b) {
                      if (a.span.line != b.span.line) return a.span.line < b.span.line;
                      if (a.span.column != b.span.column) return a.span.column < b.span.column;
                      return a.message < b.message;
                  });
        warnings.insert(warnings.end(),
                        std::make_move_iterator(unitWarnings.begin()),
                        std::make_move_iterator(unitWarnings.end()));
    }
    return warnings;
}

} // namespace driver_detail

} // namespace claw::driver
