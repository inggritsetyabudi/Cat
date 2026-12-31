#include "claw_driver/driver_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/workspace/workspace.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

// Unused imports (CAT0301), the import half of the dead-code
// analysis in driver_dead_code.cpp. An import is reported only when
// its local name appears nowhere in the module: the name collector
// below walks every declaration, signature, type, pattern, and
// expression in the AST, including dead branches, unreachable
// tails, `raw` blocks, and unreachable private functions, so a
// name written anywhere counts as used. Name-based collection can
// only over-approximate use (a shadowing local counts), never
// invent a false positive.
//
// An import can also be load-bearing without its name being
// written, and those cases are guarded against the resolved
// imported bindings: importing a shape/choice/contract registers
// its exported methods, contract implementations, fields, and
// variants for receiver/field/pattern resolution, and a contract
// implementation travelling with the import can satisfy a generic
// bound or an f-string `Show` requirement for a value obtained
// without naming its type. When the module plausibly exercises
// that surface (a matching member/variant name, a bound, or an
// f-string), the import is treated as used.

namespace claw::driver {

using namespace claw::frontend;

namespace {

struct NameUses {
    std::set<std::string> names;
    std::set<std::string> members;
    bool hasFString = false;
    bool hasBound = false;
};

class NameCollector {
public:
    NameUses run(const ModuleDecl& module) {
        for (const auto& decl : module.declarations) {
            walkDecl(decl.get());
        }
        return std::move(uses_);
    }

private:
    void use(const std::string& name) {
        if (!name.empty()) uses_.names.insert(name);
    }

    void walkType(const TypeNode* type) {
        if (!type) return;
        if (!type->isIntegerConst) use(type->name);
        use(type->scopeName);
        use(type->viewScope);
        for (const auto& param : type->params) walkType(param.get());
        walkType(type->fnReturnType.get());
    }

    void walkBounds(const std::vector<TypeBound>& bounds) {
        for (const auto& bound : bounds) {
            uses_.hasBound = true;
            use(bound.contract);
            for (const auto& arg : bound.contractArgs) walkType(arg.get());
        }
    }

    void walkAnnotations(const Decl& decl) {
        for (const auto& annotation : decl.annotations) {
            for (const auto& arg : annotation.args) use(arg);
        }
    }

    void walkFn(const FnDecl& fn) {
        walkAnnotations(fn);
        walkBounds(fn.bounds);
        for (const auto& param : fn.params) walkType(param.type.get());
        walkType(fn.returnType.get());
        walkBlock(fn.body.get());
    }

    void walkDecl(const Decl* decl) {
        if (!decl) return;
        if (const auto* fn = dynamic_cast<const FnDecl*>(decl)) {
            walkFn(*fn);
        } else if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl)) {
            walkAnnotations(*shape);
            for (const auto& field : shape->fields) walkType(field.type.get());
        } else if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl)) {
            walkAnnotations(*choice);
            for (const auto& variant : choice->variants) {
                for (const auto& payload : variant.payloads) {
                    walkType(payload.type.get());
                }
            }
        } else if (const auto* impl = dynamic_cast<const ImplementsDecl*>(decl)) {
            walkAnnotations(*impl);
            use(impl->typeName);
            for (const auto& arg : impl->targetArgs) walkType(arg.get());
            if (impl->contractName) use(*impl->contractName);
            for (const auto& arg : impl->contractArgs) walkType(arg.get());
            walkBounds(impl->bounds);
            for (const auto& method : impl->methods) {
                if (method) walkFn(*method);
            }
        } else if (const auto* contract = dynamic_cast<const ContractDecl*>(decl)) {
            walkAnnotations(*contract);
            for (const auto& method : contract->methods) {
                if (method) walkFn(*method);
            }
        } else if (const auto* stat = dynamic_cast<const StaticDecl*>(decl)) {
            walkAnnotations(*stat);
            walkType(stat->type.get());
            walkExpr(stat->init.get());
        }
    }

    void walkPattern(const PickPattern* pattern) {
        if (!pattern) return;
        // A pattern name may be a variant tag of an imported choice
        // or a plain binding; either way it counts as a name use.
        use(pattern->name);
        for (const auto& element : pattern->elements) {
            walkPattern(element.get());
        }
    }

    void walkBranches(const std::vector<PickBranch>& branches) {
        for (const auto& branch : branches) {
            walkPattern(branch.pattern.get());
            walkBlock(branch.body.get());
        }
    }

    void walkBlock(const BlockStmt* block) {
        if (!block) return;
        for (const auto& stmt : block->statements) walkStmt(stmt.get());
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
            walkExpr(assign->target.get());
            walkExpr(assign->value.get());
        } else if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
            walkType(binding->type.get());
            walkPattern(binding->tuplePattern.get());
            walkExpr(binding->value.get());
        } else if (const auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
            walkType(tryStmt->type.get());
            walkExpr(tryStmt->expr.get());
            walkBlock(tryStmt->failBlock.get());
        } else if (const auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
            walkExpr(ifStmt->condition.get());
            walkBlock(ifStmt->thenBlock.get());
            walkBlock(ifStmt->elseBlock.get());
        } else if (const auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
            walkExpr(loop->condition.get());
            walkBlock(loop->body.get());
        } else if (const auto* scan = dynamic_cast<const ScanStmt*>(stmt)) {
            walkExpr(scan->iterable.get());
            walkBlock(scan->body.get());
        } else if (const auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
            walkBlock(scope->body.get());
        } else if (const auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
            walkExpr(pick->value.get());
            walkBranches(pick->branches);
        } else if (const auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
            walkBlock(raw->body.get());
        }
    }

    void walkExpr(const Expr* expr) {
        if (!expr) return;
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            use(ident->name);
        } else if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
            walkExpr(binary->left.get());
            // The variant tag after `is` names a variant of the
            // picked choice, which may be an imported one.
            walkExpr(binary->right.get());
        } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
            walkExpr(unary->operand.get());
            walkType(unary->castTarget.get());
        } else if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            walkExpr(call->callee.get());
            for (const auto& arg : call->typeArgs) walkType(arg.get());
            for (const auto& arg : call->args) walkExpr(arg.get());
        } else if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            walkExpr(member->object.get());
            if (!member->member.empty()) uses_.members.insert(member->member);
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
            use(shape->name);
            use(shape->scopeName);
            for (const auto& field : shape->fields) walkExpr(field.value.get());
        } else if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            walkExpr(ifExpr->condition.get());
            walkBlock(ifExpr->thenBlock.get());
            walkBlock(ifExpr->elseBlock.get());
        } else if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
            walkExpr(pick->value.get());
            walkBranches(pick->branches);
        } else if (const auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
            for (const auto& param : closure->params) walkType(param.type.get());
            walkExpr(closure->bodyExpr.get());
            walkBlock(closure->bodyBlock.get());
        } else if (const auto* fstring = dynamic_cast<const FStringExpr*>(expr)) {
            for (const auto& part : fstring->parts) {
                if (part.expr) uses_.hasFString = true;
                walkExpr(part.expr.get());
            }
        }
    }

    NameUses uses_;
};

bool anyMemberUsed(const std::set<std::string>& members,
                   const std::vector<std::string>& candidates) {
    for (const auto& candidate : candidates) {
        if (members.count(candidate) != 0) return true;
    }
    return false;
}

template <typename Map>
bool anyKeyUsed(const std::set<std::string>& used, const Map& map) {
    for (const auto& entry : map) {
        if (used.count(entry.first) != 0) return true;
    }
    return false;
}

// True when an imported callable carries a contract bound, so a
// call in this module can require a contract implementation that
// travelled with another import.
bool importedBoundExists(const claw::workspace::LoadedUnit& unit) {
    for (const auto& binding : unit.importedBindings) {
        if (binding.functionSignature &&
            !binding.functionSignature->bounds.empty()) {
            return true;
        }
        for (const auto& entry : binding.exportedMethods) {
            if (!entry.second.bounds.empty()) return true;
        }
        for (const auto& impl : binding.exportedContractImpls) {
            for (const auto& entry : impl.methods) {
                if (!entry.second.bounds.empty()) return true;
            }
        }
    }
    return false;
}

// True when the import may be exercised without its name being
// written (see the file comment).
bool implicitlyUsed(const ImportedBinding& binding, const NameUses& uses,
                    bool boundContext) {
    if (anyKeyUsed(uses.members, binding.exportedMethods)) return true;
    for (const auto& impl : binding.exportedContractImpls) {
        if (anyKeyUsed(uses.members, impl.methods)) return true;
    }
    if (binding.contractInfo &&
        anyKeyUsed(uses.members, binding.contractInfo->methods)) {
        return true;
    }
    bool derived = false;
    if (binding.shapeInfo) {
        if (anyMemberUsed(uses.members, binding.shapeInfo->fieldOrder)) {
            return true;
        }
        derived = !binding.shapeInfo->derivedContracts.empty();
    }
    if (binding.choiceInfo) {
        if (anyMemberUsed(uses.names, binding.choiceInfo->variantOrder)) {
            return true;
        }
        derived = derived || !binding.choiceInfo->derivedContracts.empty();
    }
    if (derived && (uses.members.count("show") != 0 ||
                    uses.members.count("default") != 0)) {
        return true;
    }
    const bool carriesImpl = !binding.exportedContractImpls.empty() || derived;
    return carriesImpl && boundContext;
}

} // namespace

namespace driver_detail {

std::vector<Diagnostic> collectUnusedImportWarnings(
    const claw::workspace::LoadedUnit& unit) {
    std::vector<Diagnostic> warnings;
    if (!unit.ast) return warnings;
    const NameUses uses = NameCollector().run(*unit.ast);
    const bool boundContext =
        uses.hasBound || uses.hasFString || importedBoundExists(unit);

    auto report = [&](SourceSpan span, const std::string& name, bool grouped) {
        Diagnostic diagnostic;
        diagnostic.severity = DiagnosticSeverity::Warning;
        diagnostic.stage = "dead-code";
        diagnostic.message =
            "unused import '" + name +
            "': it is never used in this module. Hint: " +
            (grouped ? "remove '" + name + "' from the import"
                     : "remove the import") +
            ", or use '" + name + "' if it was meant to be used.";
        diagnostic.span = span;
        diagnostic.path = unit.path.string();
        warnings.push_back(std::move(diagnostic));
    };

    auto check = [&](SourceSpan span, const std::string& name, bool grouped) {
        if (name.empty() || name.front() == '_') return;
        if (uses.names.count(name) != 0) return;
        bool resolved = false;
        for (const auto& binding : unit.importedBindings) {
            if (binding.name != name) continue;
            resolved = true;
            if (implicitlyUsed(binding, uses, boundContext)) return;
        }
        // Without a resolved binding the import's effect cannot be
        // proven empty, so it is not reported.
        if (!resolved) return;
        report(span, name, grouped);
    };

    for (const auto& imp : unit.ast->imports) {
        if (imp.isShared) continue; // re-export is the use
        if (!imp.items.empty()) {
            for (const auto& item : imp.items) {
                check(item.alias.empty() ? spanOr(item.span, imp.span)
                                         : spanOr(item.aliasSpan, imp.span),
                      item.alias.empty() ? item.name : item.alias,
                      true);
            }
            continue;
        }
        std::string name = imp.alias;
        if (name.empty()) {
            const size_t dot = imp.modulePath.rfind('.');
            name = dot == std::string::npos
                ? imp.modulePath
                : imp.modulePath.substr(dot + 1);
        }
        check(imp.span, name, false);
    }
    return warnings;
}

} // namespace driver_detail

} // namespace claw::driver
