#include "claw_driver/driver_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/driver_dead_code_diverge.h"
#include "claw_driver/workspace/workspace.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Unused private declarations (CAT0301), the declaration half of
// the dead-code analysis in driver_dead_code.cpp. A private
// shape, choice, contract, or static can only be referenced from
// its own module -- importing one is rejected, and a `share`
// signature that leaks a private type is the one written
// reference that travels -- so reachability inside this module
// decides. One graph holds callables and declarations together:
// a declaration referenced only from dead code is itself dead,
// and a static initializer only keeps what it references alive
// when the static itself is reachable.
//
// Roots are `main`, `share` declarations, `@test` and body-less
// (foreign) functions, contract-implementation and `share`
// methods (dispatch can arrive through a bound, an operator, an
// f-string `Show`, or another module, with no call written here),
// and every `implements` block's target and contract (the block
// registers dispatch for its type even when no method call is
// written in this module). `@derive` is not a root for the
// annotated type: a derived `Show`/`Default` on a type nothing
// references is still dead. It does mark the contracts it names.
//
// A reference is marked where semantic resolution would resolve
// it, not by raw name counting: a type name in a type position
// (parameter, field, payload, return, generic argument, bound,
// cast target, `static`), a shape literal name, an `implements`
// target or contract, a bound contract, a variant tag where a
// value is constructed, picked, or tested with `is` (the choice
// name itself may never be written), and a value name that does
// not resolve to a local binding. A local binding or a type
// parameter shadowing a declaration's name is not a reference to
// it. Member names (`.name`) still over-approximate: the receiver
// type is not known here, so any receiver counts, which can only
// keep a declaration alive, never invent a false positive. Dead
// branches and unreachable tails are pruned exactly as in
// driver_dead_code.cpp (shared helpers), and `raw` blocks count
// the references written in them.
//
// Two sub-declaration forms ride on the same graph, each with
// its false-positive guard proven against semantic analysis:
//   * a field of a reachable private shape that reachable code
//     never reads. `share` fields are exempt (another module may
//     read them through a leaked value; a private field read
//     cross-module is rejected), a shape with `@derive(Show)` is
//     exempt (the derived `show` reads every field, and an
//     f-string or bound dispatch needs no written call), and
//     view shapes are exempt for now. Aggregates have no
//     comparison or printing without a written `equal`/`show`
//     method, and those bodies are in the graph, so no implicit
//     field read hides outside it. A plain `=` assignment to the
//     field is a write, not a read; compound assignment, a
//     borrow of the field, and any other member access read it.
//   * a variant of a reachable private choice that reachable
//     code never uses: constructing it, handling it in a `pick`
//     pattern, and testing it with `is` are all uses (an
//     exhaustive `pick` over a variant only another module
//     constructs today is correct code, not dead code). A
//     variant no reachable code mentions at all stays dead. A
//     choice with `@derive(Default)` is exempt only to avoid
//     cascading a
//     dead-code warning on top of the frontend rejection of that
//     derive (ratified design decision, 2026-12-23: rejected by design). Variants
//     of a `share` choice are exempt with the choice (another
//     module that imports it constructs them by bare tag).
// `share` declarations are entry points and are never reported.

namespace claw::driver {

using namespace driver_detail;
using namespace claw::frontend;

namespace {

// The references one graph node makes.
struct Refs {
    // Declaration/function names referenced in a resolved
    // position (type, value, literal, bound, implements, tag).
    std::set<std::string> names;
    // `.name` member accesses: method-call candidates.
    std::set<std::string> members;
    // `.name` accesses that read a field of that name (a plain
    // `=` assignment target does not).
    std::set<std::string> fieldReads;
    // Choice variant tags used by bare name: constructed as a
    // value, handled in a `pick` pattern, or tested with `is`.
    std::set<std::string> variantUses;
};

// Collects the references of one declaration or callable body.
// Local binding scopes and the type parameters in scope decide
// whether a written name resolves to a module declaration.
class RefWalker {
public:
    explicit RefWalker(
        const std::unordered_map<std::string, std::vector<std::string>>&
            choicesByVariant)
        : choicesByVariant_(choicesByVariant) {}

    Refs refs;

    void setTypeParams(std::set<std::string> params) {
        typeParams_ = std::move(params);
    }

    void walkType(const TypeNode* type) {
        if (!type) return;
        if (!type->isIntegerConst && !type->name.empty() &&
            typeParams_.count(type->name) == 0) {
            refs.names.insert(type->name);
        }
        for (const auto& param : type->params) walkType(param.get());
        walkType(type->fnReturnType.get());
    }

    void walkBounds(const std::vector<TypeBound>& bounds) {
        for (const auto& bound : bounds) {
            refs.names.insert(bound.contract);
            for (const auto& arg : bound.contractArgs) walkType(arg.get());
        }
    }

    void walkDeriveArgs(const Decl& decl) {
        for (const auto& annotation : decl.annotations) {
            if (annotation.name != "derive") continue;
            for (const auto& arg : annotation.args) refs.names.insert(arg);
        }
    }

    void walkSignature(const FnDecl& fn) {
        walkBounds(fn.bounds);
        for (const auto& param : fn.params) walkType(param.type.get());
        walkType(fn.returnType.get());
    }

    void walkFunctionBody(const FnDecl& fn) {
        if (!fn.body) return;
        scopes_.emplace_back();
        for (const auto& param : fn.params) define(param.name);
        walkBlock(fn.body.get());
        scopes_.pop_back();
    }

    void walkExpr(const Expr* expr) {
        if (!expr) return;
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            useValueName(ident->name);
        } else if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
            walkExpr(binary->left.get());
            if (binary->op == "is") {
                // The tag after `is` tests a variant: a use,
                // exactly like handling it in `pick`.
                if (const auto* tag =
                        dynamic_cast<const IdentExpr*>(binary->right.get())) {
                    useVariantTag(tag->name);
                } else {
                    walkExpr(binary->right.get());
                }
            } else {
                walkExpr(binary->right.get());
                const std::string opMethod = operatorMethodName(binary->op);
                if (!opMethod.empty() &&
                    couldDispatchOperator(binary->left.get())) {
                    refs.members.insert(opMethod);
                }
            }
        } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
            walkExpr(unary->operand.get());
            walkType(unary->castTarget.get());
        } else if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            walkExpr(call->callee.get());
            for (const auto& arg : call->typeArgs) walkType(arg.get());
            for (const auto& arg : call->args) walkExpr(arg.get());
        } else if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            useMember(member->member, true);
            walkExpr(member->object.get());
            for (const auto& arg : member->typeArgs) walkType(arg.get());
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
            // The literal name is the shape being constructed;
            // the field names are writes, not reads.
            refs.names.insert(shape->name);
            for (const auto& field : shape->fields) walkExpr(field.value.get());
        } else if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            walkIf(ifExpr->condition.get(), ifExpr->thenBlock.get(),
                   ifExpr->elseBlock.get());
        } else if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
            walkExpr(pick->value.get());
            walkPickBranches(pick->branches);
        } else if (const auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
            for (const auto& param : closure->params) {
                walkType(param.type.get());
            }
            scopes_.emplace_back();
            for (const auto& param : closure->params) define(param.name);
            walkExpr(closure->bodyExpr.get());
            if (closure->bodyBlock) walkBlock(closure->bodyBlock.get());
            scopes_.pop_back();
        } else if (const auto* fstring = dynamic_cast<const FStringExpr*>(expr)) {
            for (const auto& part : fstring->parts) walkExpr(part.expr.get());
        }
    }

private:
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

    void define(const std::string& name) {
        if (!name.empty() && !scopes_.empty()) scopes_.back().insert(name);
    }

    bool isLocal(const std::string& name) const {
        for (const auto& scope : scopes_) {
            if (scope.count(name) != 0) return true;
        }
        return false;
    }

    // A variant tag written as a value constructs the variant;
    // in a pattern or after `is` it handles/tests it. All three
    // are uses: exhaustive handling of a variant nothing local
    // constructs yet is live code (integration batch 28). Either way the
    // choice is referenced even when its name is never written.
    // A tag shared by several choices marks them all:
    // over-approximating use is the safe direction.
    void useVariantTag(const std::string& tag) {
        const auto it = choicesByVariant_.find(tag);
        if (it == choicesByVariant_.end()) return;
        for (const auto& choice : it->second) refs.names.insert(choice);
        refs.variantUses.insert(tag);
    }

    void useValueName(const std::string& name) {
        // A name resolving to a local binding is not a reference
        // to a same-named module declaration.
        if (name.empty() || isLocal(name)) return;
        refs.names.insert(name);
        useVariantTag(name);
    }

    void useMember(const std::string& name, bool readsField) {
        if (name.empty()) return;
        refs.members.insert(name);
        if (readsField) refs.fieldReads.insert(name);
    }

    void walkBlock(const BlockStmt* block) {
        if (!block) return;
        scopes_.emplace_back();
        for (const auto& stmt : block->statements) {
            walkStmt(stmt.get());
            // References in the unreachable tail keep nothing
            // alive, exactly as in the binding analysis.
            if (stmtDiverges(stmt.get())) break;
        }
        scopes_.pop_back();
    }

    void walkBranch(const BlockStmt* block, bool dead) {
        if (!block || dead) return;
        walkBlock(block);
    }

    void walkIf(const Expr* condition, const BlockStmt* thenBlock,
                const BlockStmt* elseBlock) {
        walkExpr(condition);
        const auto literal = literalBool(condition);
        walkBranch(thenBlock, literal == std::optional<bool>(false));
        walkBranch(elseBlock, literal == std::optional<bool>(true));
    }

    // Marks the choices a pattern handles and returns the names
    // the pattern binds. A name matching a variant declared in
    // this module is a tag, a capitalized name is a builtin tag,
    // and anything else binds.
    void walkPattern(const PickPattern* pattern,
                     std::vector<std::string>& bindings) {
        if (!pattern) return;
        if (pattern->kind == PickPatternKind::Variant ||
            choicesByVariant_.count(pattern->name) != 0) {
            useVariantTag(pattern->name);
        } else if (pattern->kind == PickPatternKind::Binding &&
                   !pattern->name.empty() &&
                   !(pattern->name.front() >= 'A' &&
                     pattern->name.front() <= 'Z')) {
            bindings.push_back(pattern->name);
        }
        for (const auto& element : pattern->elements) {
            walkPattern(element.get(), bindings);
        }
    }

    void walkPickBranches(const std::vector<PickBranch>& branches) {
        for (const auto& branch : branches) {
            std::vector<std::string> bindings;
            walkPattern(branch.pattern.get(), bindings);
            scopes_.emplace_back();
            for (const auto& name : bindings) define(name);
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
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(assign->target.get())) {
                useValueName(ident->name);
            } else if (const auto* member =
                           dynamic_cast<const MemberExpr*>(assign->target.get())) {
                // A plain `=` writes the field; compound
                // assignment reads it first. The object chain is
                // read either way (`p.inner.x = v` reads `inner`).
                useMember(member->member, assign->op != "=");
                walkExpr(member->object.get());
                for (const auto& arg : member->typeArgs) walkType(arg.get());
            } else {
                walkExpr(assign->target.get());
            }
        } else if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
            walkType(binding->type.get());
            walkExpr(binding->value.get());
            if (binding->tuplePattern) {
                std::vector<std::string> bindings;
                collectBindingNames(binding->tuplePattern.get(), bindings);
                for (const auto& name : bindings) define(name);
            } else {
                define(binding->name);
            }
        } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
            walkType(tryStmt->type.get());
            walkExpr(tryStmt->expr.get());
            if (tryStmt->failBlock) {
                scopes_.emplace_back();
                define(tryStmt->failName);
                walkBlock(tryStmt->failBlock.get());
                scopes_.pop_back();
            }
            define(tryStmt->name);
        } else if (const auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
            walkIf(ifStmt->condition.get(), ifStmt->thenBlock.get(),
                   ifStmt->elseBlock.get());
        } else if (const auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
            walkExpr(loop->condition.get());
            walkBranch(loop->body.get(),
                       literalBool(loop->condition.get()) ==
                           std::optional<bool>(false));
        } else if (const auto* scan = dynamic_cast<const ScanStmt*>(stmt)) {
            walkExpr(scan->iterable.get());
            scopes_.emplace_back();
            define(scan->itemName);
            define(scan->indexName);
            walkBlock(scan->body.get());
            scopes_.pop_back();
        } else if (const auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
            walkBlock(scope->body.get());
        } else if (const auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
            walkExpr(pick->value.get());
            walkPickBranches(pick->branches);
        } else if (const auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
            walkBlock(raw->body.get());
        }
    }

    void collectBindingNames(const PickPattern* pattern,
                             std::vector<std::string>& bindings) {
        if (!pattern) return;
        if (pattern->kind == PickPatternKind::Binding &&
            !pattern->name.empty()) {
            bindings.push_back(pattern->name);
        }
        for (const auto& element : pattern->elements) {
            collectBindingNames(element.get(), bindings);
        }
    }

    const std::unordered_map<std::string, std::vector<std::string>>&
        choicesByVariant_;
    std::vector<std::set<std::string>> scopes_;
    std::set<std::string> typeParams_;
};

enum class NodeKind { Callable, Shape, Choice, Contract, Static };

struct Node {
    NodeKind kind = NodeKind::Callable;
    std::string name;
    const Decl* decl = nullptr;
    bool root = false;
    bool isMethod = false;
    Refs refs;
};

bool reportableName(const std::string& name) {
    // Only the exact '_' marker is exempt; a '_x' escape for
    // declarations is not decided, and semantic analysis rejects
    // '_'-prefixed field/static/variant names anyway.
    return !name.empty() && name != "_";
}

bool derives(const Decl& decl, const std::string& contract) {
    for (const auto& annotation : decl.annotations) {
        if (annotation.name != "derive") continue;
        for (const auto& arg : annotation.args) {
            if (arg == contract) return true;
        }
    }
    return false;
}

std::set<std::string> paramSet(const std::vector<std::string>& params) {
    return {params.begin(), params.end()};
}

} // namespace

namespace driver_detail {

std::vector<Diagnostic> collectDeadDeclWarnings(
    const claw::workspace::LoadedUnit& unit) {
    std::vector<Diagnostic> warnings;
    if (!unit.ast) return warnings;
    const ModuleDecl& module = *unit.ast;

    std::unordered_map<std::string, std::vector<std::string>> choicesByVariant;
    std::set<std::string> declaredTypeNames;
    for (const auto& decl : module.declarations) {
        if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            declaredTypeNames.insert(choice->name);
            for (const auto& variant : choice->variants) {
                choicesByVariant[variant.tag].push_back(choice->name);
            }
        } else if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            declaredTypeNames.insert(shape->name);
        } else if (const auto* contract =
                       dynamic_cast<const ContractDecl*>(decl.get())) {
            declaredTypeNames.insert(contract->name);
        }
    }

    std::vector<Node> nodes;
    auto addCallable = [&](const FnDecl& fn, bool root, bool isMethod,
                           std::set<std::string> typeParams) {
        Node node;
        node.kind = NodeKind::Callable;
        node.name = fn.name;
        node.decl = &fn;
        node.root = root;
        node.isMethod = isMethod;
        RefWalker walker(choicesByVariant);
        for (const auto& param : fn.typeParams) typeParams.insert(param);
        walker.setTypeParams(std::move(typeParams));
        walker.walkSignature(fn);
        walker.walkFunctionBody(fn);
        node.refs = std::move(walker.refs);
        nodes.push_back(std::move(node));
    };

    for (const auto& decl : module.declarations) {
        if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            const bool root = fn->isShared || fn->name == "main" || !fn->body ||
                fn->hasAnnotation("test");
            addCallable(*fn, root, false, {});
        } else if (const auto* impl =
                       dynamic_cast<const ImplementsDecl*>(decl.get())) {
            // The block itself is a root reference to its target
            // and contract. Names in the target brackets that
            // match a declared type are concrete arguments
            // (`implements Box[Node]`), not type parameters.
            std::set<std::string> implParams;
            for (const auto& param : impl->typeParams) {
                if (declaredTypeNames.count(param) == 0) {
                    implParams.insert(param);
                }
            }
            Node rootNode;
            rootNode.root = true;
            RefWalker walker(choicesByVariant);
            walker.setTypeParams(implParams);
            walker.refs.names.insert(impl->typeName);
            for (const auto& arg : impl->targetArgs) walker.walkType(arg.get());
            if (impl->contractName) walker.refs.names.insert(*impl->contractName);
            for (const auto& arg : impl->contractArgs) walker.walkType(arg.get());
            walker.walkBounds(impl->bounds);
            rootNode.refs = std::move(walker.refs);
            nodes.push_back(std::move(rootNode));

            const bool contractImpl = impl->contractName.has_value();
            for (const auto& method : impl->methods) {
                if (!method) continue;
                addCallable(*method, contractImpl || method->isShared ||
                                         !method->body,
                            true, implParams);
            }
        } else if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            Node node;
            node.kind = NodeKind::Shape;
            node.name = shape->name;
            node.decl = shape;
            node.root = shape->isShared;
            RefWalker walker(choicesByVariant);
            walker.setTypeParams(paramSet(shape->typeParams));
            walker.walkDeriveArgs(*shape);
            for (const auto& field : shape->fields) walker.walkType(field.type.get());
            node.refs = std::move(walker.refs);
            nodes.push_back(std::move(node));
        } else if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            Node node;
            node.kind = NodeKind::Choice;
            node.name = choice->name;
            node.decl = choice;
            node.root = choice->isShared;
            RefWalker walker(choicesByVariant);
            walker.setTypeParams(paramSet(choice->typeParams));
            walker.walkDeriveArgs(*choice);
            for (const auto& variant : choice->variants) {
                for (const auto& payload : variant.payloads) {
                    walker.walkType(payload.type.get());
                }
            }
            node.refs = std::move(walker.refs);
            nodes.push_back(std::move(node));
        } else if (const auto* contract =
                       dynamic_cast<const ContractDecl*>(decl.get())) {
            Node node;
            node.kind = NodeKind::Contract;
            node.name = contract->name;
            node.decl = contract;
            node.root = contract->isShared;
            RefWalker walker(choicesByVariant);
            for (const auto& method : contract->methods) {
                if (!method) continue;
                std::set<std::string> params = paramSet(contract->typeParams);
                for (const auto& param : method->typeParams) params.insert(param);
                walker.setTypeParams(std::move(params));
                walker.walkSignature(*method);
                walker.walkFunctionBody(*method);
            }
            node.refs = std::move(walker.refs);
            nodes.push_back(std::move(node));
        } else if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
            Node node;
            node.kind = NodeKind::Static;
            node.name = stat->name;
            node.decl = stat;
            node.root = stat->isShared;
            RefWalker walker(choicesByVariant);
            walker.walkType(stat->type.get());
            walker.walkExpr(stat->init.get());
            node.refs = std::move(walker.refs);
            nodes.push_back(std::move(node));
        }
    }

    // Edges by name. A name shared by several nodes (which
    // semantic analysis rejects as a duplicate) marks them all:
    // over-approximating use is the safe direction.
    std::unordered_map<std::string, std::vector<size_t>> nodesByName;
    std::unordered_map<std::string, std::vector<size_t>> methodsByName;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name.empty()) continue;
        if (nodes[i].isMethod) {
            methodsByName[nodes[i].name].push_back(i);
        } else {
            nodesByName[nodes[i].name].push_back(i);
        }
    }
    std::vector<bool> reachable(nodes.size(), false);
    std::vector<size_t> worklist;
    auto mark = [&](size_t index) {
        if (!reachable[index]) {
            reachable[index] = true;
            worklist.push_back(index);
        }
    };
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].root) mark(i);
    }
    while (!worklist.empty()) {
        const size_t index = worklist.back();
        worklist.pop_back();
        for (const auto& name : nodes[index].refs.names) {
            const auto it = nodesByName.find(name);
            if (it != nodesByName.end()) {
                for (const size_t target : it->second) mark(target);
            }
        }
        for (const auto& member : nodes[index].refs.members) {
            const auto it = methodsByName.find(member);
            if (it != methodsByName.end()) {
                for (const size_t target : it->second) mark(target);
            }
        }
    }

    std::set<std::string> reachableFieldReads;
    std::set<std::string> reachableVariantUses;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!reachable[i]) continue;
        reachableFieldReads.insert(nodes[i].refs.fieldReads.begin(),
                                   nodes[i].refs.fieldReads.end());
        reachableVariantUses.insert(
            nodes[i].refs.variantUses.begin(),
            nodes[i].refs.variantUses.end());
    }

    auto report = [&](SourceSpan span, std::string message) {
        Diagnostic diagnostic;
        diagnostic.severity = DiagnosticSeverity::Warning;
        diagnostic.stage = "dead-code";
        diagnostic.message = std::move(message);
        diagnostic.span = span;
        diagnostic.path = unit.path.string();
        warnings.push_back(std::move(diagnostic));
    };

    for (size_t i = 0; i < nodes.size(); ++i) {
        const Node& node = nodes[i];
        if (node.kind == NodeKind::Callable || !reportableName(node.name)) {
            continue;
        }
        const bool shared = node.decl && node.decl->isShared;
        if (!reachable[i]) {
            if (shared) continue;
            std::string kind;
            std::string hint;
            switch (node.kind) {
                case NodeKind::Shape: kind = "shape"; break;
                case NodeKind::Choice: kind = "choice"; break;
                case NodeKind::Contract: kind = "contract"; break;
                case NodeKind::Static: kind = "static"; break;
                case NodeKind::Callable: break;
            }
            if (node.kind == NodeKind::Static) {
                hint = "Hint: remove it, or use it from reachable code.";
            } else {
                hint = "Hint: remove it, use it from reachable code, or "
                       "mark it 'share' if other modules should use it.";
            }
            report(spanOr(node.decl->nameSpan, node.decl->span),
                   "unused private " + kind + " '" + node.name +
                       "': it is never referenced from 'main', a 'share' "
                       "declaration, or any other entry point in this "
                       "module. " +
                       hint);
            continue;
        }
        if (shared) continue;
        if (node.kind == NodeKind::Shape) {
            const auto* shape = static_cast<const ShapeDecl*>(node.decl);
            if (shape->isViewShape || derives(*shape, "Show")) continue;
            for (const auto& field : shape->fields) {
                if (field.isShared || !reportableName(field.name) ||
                    reachableFieldReads.count(field.name) != 0) {
                    continue;
                }
                report(field.span,
                       "field '" + field.name + "' of shape '" + shape->name +
                           "' is never read: no reachable code in this "
                           "module reads its value. Hint: remove the "
                           "field, read it from reachable code, or mark "
                           "it 'share' if other modules should read it.");
            }
        } else if (node.kind == NodeKind::Choice) {
            const auto* choice = static_cast<const ChoiceDecl*>(node.decl);
            if (derives(*choice, "Default")) continue;
            for (const auto& variant : choice->variants) {
                if (!reportableName(variant.tag) ||
                    reachableVariantUses.count(variant.tag) != 0) {
                    continue;
                }
                report(variant.span,
                       "variant '" + variant.tag + "' of choice '" +
                           choice->name +
                           "' is never used: no reachable code "
                           "constructs it, handles it in a `pick` "
                           "pattern, or tests it with `is`. Hint: "
                           "remove the variant, use it from reachable "
                           "code, or mark the choice 'share' if other "
                           "modules should use it.");
            }
        }
    }

    std::sort(warnings.begin(), warnings.end(),
              [](const Diagnostic& a, const Diagnostic& b) {
                  if (a.span.line != b.span.line) return a.span.line < b.span.line;
                  if (a.span.column != b.span.column) {
                      return a.span.column < b.span.column;
                  }
                  return a.message < b.message;
              });
    return warnings;
}

} // namespace driver_detail

} // namespace claw::driver
