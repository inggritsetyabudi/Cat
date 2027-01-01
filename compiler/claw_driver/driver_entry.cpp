#include "claw_driver/driver_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/workspace/workspace.h"

#include <filesystem>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {

bool isRootMainEntryUnit(
    const claw::workspace::LoadedProject& project,
    const claw::workspace::LoadedUnit& unit) {
    // Root main.cat only: a main.cat in a subfolder (src/
    // included) is an ordinary module file, never the entry.
    return project.structuredPackage &&
        unit.path.filename() == "main.cat" &&
        std::filesystem::weakly_canonical(unit.path.parent_path()) == std::filesystem::weakly_canonical(project.packageRoot);
}

const claw::frontend::FnDecl* findDeclaredMain(const claw::frontend::ModuleDecl* module) {
    if (!module) {
        return nullptr;
    }

    for (const auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get())) {
            if (fn->name == "main") {
                return fn;
            }
        }
    }

    return nullptr;
}

size_t countDeclaredMains(const claw::frontend::ModuleDecl* module) {
    if (!module) {
        return 0;
    }

    size_t count = 0;
    for (const auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get())) {
            if (fn->name == "main") {
                ++count;
            }
        }
    }

    return count;
}

bool containsMainCallExpr(const claw::frontend::Expr* expr) {
    if (!expr) {
        return false;
    }

    if (auto* call = dynamic_cast<const claw::frontend::CallExpr*>(expr)) {
        if (auto* ident = dynamic_cast<const claw::frontend::IdentExpr*>(call->callee.get())) {
            if (ident->name == "main") {
                return true;
            }
        }

        if (containsMainCallExpr(call->callee.get())) {
            return true;
        }
        for (const auto& arg : call->args) {
            if (containsMainCallExpr(arg.get())) {
                return true;
            }
        }
        return false;
    }

    if (auto* binary = dynamic_cast<const claw::frontend::BinaryExpr*>(expr)) {
        return containsMainCallExpr(binary->left.get()) || containsMainCallExpr(binary->right.get());
    }
    if (auto* member = dynamic_cast<const claw::frontend::MemberExpr*>(expr)) {
        return containsMainCallExpr(member->object.get());
    }
    if (auto* index = dynamic_cast<const claw::frontend::IndexExpr*>(expr)) {
        return containsMainCallExpr(index->object.get()) || containsMainCallExpr(index->index.get());
    }
    if (auto* borrow = dynamic_cast<const claw::frontend::BorrowExpr*>(expr)) {
        return containsMainCallExpr(borrow->target.get());
    }

    return false;
}

const claw::frontend::AstNode* findMainCallNode(const claw::frontend::Stmt* stmt) {
    if (!stmt) {
        return nullptr;
    }

    if (auto* exprStmt = dynamic_cast<const claw::frontend::ExprStmt*>(stmt)) {
        return containsMainCallExpr(exprStmt->expr.get()) ? exprStmt->expr.get() : nullptr;
    }
    if (auto* returnStmt = dynamic_cast<const claw::frontend::ReturnStmt*>(stmt)) {
        return containsMainCallExpr(returnStmt->value.get()) ? returnStmt->value.get() : nullptr;
    }
    if (auto* assign = dynamic_cast<const claw::frontend::AssignStmt*>(stmt)) {
        if (containsMainCallExpr(assign->target.get())) {
            return assign->target.get();
        }
        return containsMainCallExpr(assign->value.get()) ? assign->value.get() : nullptr;
    }
    if (auto* bind = dynamic_cast<const claw::frontend::BindingStmt*>(stmt)) {
        return containsMainCallExpr(bind->value.get()) ? bind->value.get() : nullptr;
    }
    if (auto* tryStmt = dynamic_cast<const claw::frontend::TryStmt*>(stmt)) {
        if (containsMainCallExpr(tryStmt->expr.get())) {
            return tryStmt->expr.get();
        }
        if (tryStmt->failBlock) {
            for (const auto& nested : tryStmt->failBlock->statements) {
                if (const auto* found = findMainCallNode(nested.get())) {
                    return found;
                }
            }
        }
        return nullptr;
    }
    if (auto* ifStmt = dynamic_cast<const claw::frontend::IfStmt*>(stmt)) {
        if (containsMainCallExpr(ifStmt->condition.get())) {
            return ifStmt->condition.get();
        }
        for (const auto& nested : ifStmt->thenBlock->statements) {
            if (const auto* found = findMainCallNode(nested.get())) {
                return found;
            }
        }
        if (ifStmt->elseBlock) {
            for (const auto& nested : ifStmt->elseBlock->statements) {
                if (const auto* found = findMainCallNode(nested.get())) {
                    return found;
                }
            }
        }
        return nullptr;
    }
    if (auto* loop = dynamic_cast<const claw::frontend::LoopStmt*>(stmt)) {
        if (containsMainCallExpr(loop->condition.get())) {
            return loop->condition.get();
        }
        for (const auto& nested : loop->body->statements) {
            if (const auto* found = findMainCallNode(nested.get())) {
                return found;
            }
        }
        return nullptr;
    }
    if (auto* scan = dynamic_cast<const claw::frontend::ScanStmt*>(stmt)) {
        if (containsMainCallExpr(scan->iterable.get())) {
            return scan->iterable.get();
        }
        for (const auto& nested : scan->body->statements) {
            if (const auto* found = findMainCallNode(nested.get())) {
                return found;
            }
        }
        return nullptr;
    }
    if (auto* pick = dynamic_cast<const claw::frontend::PickStmt*>(stmt)) {
        if (containsMainCallExpr(pick->value.get())) {
            return pick->value.get();
        }
        for (const auto& branch : pick->branches) {
            for (const auto& nested : branch.body->statements) {
                if (const auto* found = findMainCallNode(nested.get())) {
                    return found;
                }
            }
        }
        return nullptr;
    }
    if (auto* raw = dynamic_cast<const claw::frontend::RawStmt*>(stmt)) {
        for (const auto& nested : raw->body->statements) {
            if (const auto* found = findMainCallNode(nested.get())) {
                return found;
            }
        }
        return nullptr;
    }

    return nullptr;
}

void validateMainDeclarations(const claw::workspace::LoadedProject& project) {
    std::vector<claw::frontend::Diagnostic> diagnostics;

    for (size_t i = 0; i < project.units.size(); ++i) {
        const auto& unit = project.units[i];
        if (!unit.ast) {
            continue;
        }

        const size_t mainCount = countDeclaredMains(unit.ast.get());
        if (mainCount == 0) {
            continue;
        }

        const auto* firstMain = findDeclaredMain(unit.ast.get());
        const bool isEntryUnit = i == project.entryIndex;
        const bool isWorkspaceEntry = isRootMainEntryUnit(project, unit);

        if (!isEntryUnit || (project.structuredPackage && !isWorkspaceEntry)) {
            claw::frontend::Diagnostic diagnostic;
            diagnostic.stage = "entry";
            diagnostic.message = "`fn main` is only allowed in root main.cat. Hint: move `fn main` into the workspace root `main.cat`, or rename this function if it is a helper.";
            diagnostic.span = firstMain
                ? claw::frontend::spanOr(firstMain->nameSpan, firstMain->span)
                : unit.ast->span;
            diagnostic.path = unit.path.string();
            diagnostics.push_back(std::move(diagnostic));
            continue;
        }

        if (mainCount > 1) {
            // Point at the second `main`, the one to remove or
            // rename, not at the first.
            const claw::frontend::FnDecl* secondMain = nullptr;
            size_t seenMains = 0;
            for (const auto& decl : unit.ast->declarations) {
                const auto* fn =
                    dynamic_cast<const claw::frontend::FnDecl*>(decl.get());
                if (fn && fn->name == "main" && ++seenMains == 2) {
                    secondMain = fn;
                    break;
                }
            }
            claw::frontend::Diagnostic diagnostic;
            diagnostic.stage = "entry";
            diagnostic.message = "main.cat must contain exactly one `fn main` declaration. Hint: remove this second `main`, or rename it and call it from the first `main`.";
            diagnostic.span = secondMain
                ? claw::frontend::spanOr(secondMain->nameSpan, secondMain->span)
                : unit.ast->span;
            diagnostic.path = unit.path.string();
            diagnostics.push_back(std::move(diagnostic));
        }
    }

    if (!diagnostics.empty()) {
        throw claw::frontend::DiagnosticError("Entry point validation failed.", std::move(diagnostics));
    }
}

void validateMainCalls(const claw::workspace::LoadedProject& project) {
    std::vector<claw::frontend::Diagnostic> diagnostics;

    for (const auto& unit : project.units) {
        if (!unit.ast) {
            continue;
        }

        for (const auto& decl : unit.ast->declarations) {
            auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get());
            if (!fn || !fn->body) {
                continue;
            }

            for (const auto& stmt : fn->body->statements) {
                if (const auto* found = findMainCallNode(stmt.get())) {
                    claw::frontend::Diagnostic diagnostic;
                    diagnostic.stage = "entry";
                    diagnostic.message = "`main` is the program entry point and cannot be called like a normal function. Hint: move the shared work into a helper function and call that from both places.";
                    diagnostic.span = found->span;
                    diagnostic.path = unit.path.string();
                    diagnostics.push_back(std::move(diagnostic));
                    break;
                }
            }
        }
    }

    if (!diagnostics.empty()) {
        throw claw::frontend::DiagnosticError("Entry point validation failed.", std::move(diagnostics));
    }
}

std::vector<claw::frontend::Diagnostic> collectProjectWarnings(
    const claw::workspace::LoadedProject& project) {
    std::vector<claw::frontend::Diagnostic> warnings;
    for (const auto& unit : project.units) {
        if (!unit.ast) {
            continue;
        }
        for (auto warning : unit.ast->warnings) {
            if (warning.path.empty()) {
                warning.path = unit.path.string();
            }
            warnings.push_back(std::move(warning));
        }
    }
    // Dead code (CAT0301) is a warning in every profile, release
    // included; LLVM DCE removes it from the release binary
    // (see main.cpp).
    auto deadCode = collectDeadCodeWarnings(project);
    warnings.insert(warnings.end(),
                    std::make_move_iterator(deadCode.begin()),
                    std::make_move_iterator(deadCode.end()));
    if (project.units.empty()) {
        return warnings;
    }

    const auto& unit = project.units[project.entryIndex];
    if (!isRootMainEntryUnit(project, unit) || !unit.ast) {
        return warnings;
    }

    for (const auto& decl : unit.ast->declarations) {
        if (!decl || !decl->isShared) {
            continue;
        }

        std::string name = "<decl>";
        std::string kind = "declaration";
        if (const auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get())) {
            name = fn->name;
            kind = "function";
        } else if (const auto* shape = dynamic_cast<const claw::frontend::ShapeDecl*>(decl.get())) {
            name = shape->name;
            kind = "shape";
        } else if (const auto* choice = dynamic_cast<const claw::frontend::ChoiceDecl*>(decl.get())) {
            name = choice->name;
            kind = "choice";
        }

        claw::frontend::Diagnostic diagnostic;
        diagnostic.severity = claw::frontend::DiagnosticSeverity::Warning;
        diagnostic.stage = "module";
        diagnostic.message =
            "Shared " + kind + " '" + name + "' in root main.cat has no effect because the workspace entry is not importable as a module.";
        diagnostic.span = decl->span;
        diagnostic.path = unit.path.string();
        warnings.push_back(std::move(diagnostic));
    }

    return warnings;
}

void neutralizeRootEntrySharedDecls(claw::workspace::LoadedProject& project) {
    if (project.units.empty()) {
        return;
    }

    auto& unit = project.units[project.entryIndex];
    if (!isRootMainEntryUnit(project, unit) || !unit.ast) {
        return;
    }

    for (auto& decl : unit.ast->declarations) {
        if (!decl || !decl->isShared) {
            continue;
        }
        decl->isShared = false;
    }
}

void validateEntryPoint(
    const claw::workspace::LoadedProject& project,
    const claw::frontend::SemanticAnalyzer& sema,
    bool requireEntry) {
    const auto& unit = project.units[project.entryIndex];
    const bool isRootMainEntry = isRootMainEntryUnit(project, unit);

    if (!requireEntry && !isRootMainEntry) {
        return;
    }

    const auto* module = unit.ast.get();
    const claw::frontend::FnDecl* entryFn = nullptr;
    for (const auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get())) {
            if (fn->name == "main") {
                entryFn = fn;
                break;
            }
        }
    }

    if (!entryFn) {
        claw::frontend::Diagnostic diagnostic;
        diagnostic.stage = "entry";
        diagnostic.message = "Entry module must define `fn main()` with no parameters. Hint: add `fn main() { ... }` to this file, or build the workspace whose root `main.cat` is the entry point.";
        // The module span can be a leading doc comment; point
        // at the first declaration instead when there is one.
        diagnostic.span = module->declarations.empty()
            ? module->span
            : claw::frontend::spanOr(
                  module->declarations.front()->nameSpan,
                  module->declarations.front()->span);
        diagnostic.path = unit.path.string();
        throw claw::frontend::DiagnosticError("Entry point validation failed.", {diagnostic});
    }

    const auto* signature = sema.lookupFunctionSignature(entryFn);
    const bool validReturn = signature &&
        signature->returnType.viewKind.empty() &&
        ((signature->returnType.name == "Unit") || (signature->returnType.name == "Int32"));
    if (!signature || !signature->paramTypes.empty() || !validReturn) {
        claw::frontend::Diagnostic diagnostic;
        diagnostic.stage = "entry";
        diagnostic.message = "`main` must take no parameters and return Unit or Int32. Hint: move inputs into a helper function called from `main`, and return an exit code as Int32 or nothing (Unit).";
        diagnostic.span =
            claw::frontend::spanOr(entryFn->nameSpan, entryFn->span);
        diagnostic.path = unit.path.string();
        throw claw::frontend::DiagnosticError("Entry point validation failed.", {diagnostic});
    }
}

} // namespace driver_detail

} // namespace claw::driver
