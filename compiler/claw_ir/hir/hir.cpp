#include "claw_ir/hir/hir.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"

#include <sstream>

namespace claw::frontend {

namespace {

std::string formatPickPattern(const PickPattern* pattern) {
    if (!pattern) {
        return "<pattern>";
    }
    if (pattern->kind == PickPatternKind::Wildcard) {
        return "_";
    }
    if (pattern->kind == PickPatternKind::Binding) {
        return pattern->name;
    }
    if (pattern->kind == PickPatternKind::Variant) {
        if (pattern->elements.empty()) {
            return pattern->name;
        }
        std::string text = pattern->name + "(";
        for (size_t i = 0; i < pattern->elements.size(); ++i) {
            if (i > 0) {
                text += ", ";
            }
            text += formatPickPattern(pattern->elements[i].get());
        }
        return text + ")";
    }

    std::string text = "(";
    for (size_t i = 0; i < pattern->elements.size(); ++i) {
        if (i > 0) {
            text += ", ";
        }
        text += formatPickPattern(pattern->elements[i].get());
    }
    if (pattern->elements.size() == 1) {
        text += ",";
    }
    text += ")";
    return text;
}

std::string formatTypeParams(const std::vector<std::string>& params) {
    if (params.empty()) {
        return {};
    }
    std::string text = "[";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i != 0) {
            text += ", ";
        }
        text += params[i];
    }
    return text + "]";
}

std::string formatBounds(const std::vector<BoundInfo>& bounds) {
    if (bounds.empty()) {
        return {};
    }
    std::string text = " with ";
    for (size_t i = 0; i < bounds.size(); ++i) {
        if (i != 0) {
            text += ", ";
        }
        text += bounds[i].param + ": " + bounds[i].contract;
        if (!bounds[i].contractArgs.empty()) {
            text += "[";
            for (size_t j = 0; j < bounds[i].contractArgs.size(); ++j) {
                if (j != 0) {
                    text += ", ";
                }
                text += bounds[i].contractArgs[j].describe();
            }
            text += "]";
        }
    }
    return text;
}

std::string formatAnnotation(const Annotation& annotation) {
    std::string text = "@" + annotation.name;
    if (!annotation.args.empty()) {
        text += "(";
        for (size_t i = 0; i < annotation.args.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += annotation.args[i];
        }
        text += ")";
    }
    return text;
}

std::string formatTypeNode(const TypeNode& type) {
    std::string text;
    if (type.isRawForeign) {
        text += "raw ";
    }
    if (!type.viewKind.empty()) {
        text += type.viewKind == "ref mut" ? "ref mut" : "ref";
        if (!type.viewScope.empty()) {
            text += "[" + type.viewScope + "]";
        }
        text += " ";
    }
    if (type.isFnType) {
        text += "fn(";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += formatTypeNode(*type.params[i]);
        }
        text += ") -> ";
        text += type.fnReturnType ? formatTypeNode(*type.fnReturnType)
                                   : "Unit";
        return text;
    }
    if (type.isTuple) {
        text += "(";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += formatTypeNode(*type.params[i]);
        }
        if (type.params.size() == 1) {
            text += ",";
        }
        return text + ")";
    }
    text += type.name;
    if (!type.params.empty()) {
        text += "[";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += formatTypeNode(*type.params[i]);
        }
        text += "]";
    }
    return text;
}

// Contract facts of a named type (PRD section 22 point 3): derived
// contracts plus the auto-derived Send/Sync facts. A generic type
// is Send/Sync conditionally, exactly when its parameters are.
std::string formatContractFacts(const SemanticAnalyzer& sema,
                                const std::string& name,
                                const std::vector<std::string>& typeParams,
                                const std::vector<std::string>& derived,
                                int indent) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Owned;
    for (const auto& param : typeParams) {
        ResolvedType arg;
        arg.name = param;
        arg.category = TypeCategory::Owned;
        arg.isGeneric = true;
        type.params.push_back(arg);
    }
    std::string text = std::string(static_cast<size_t>(indent) * 2, ' ') +
                       "hir.facts " + name;
    if (!derived.empty()) {
        text += " derive=[";
        for (size_t i = 0; i < derived.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += derived[i];
        }
        text += "]";
    }
    for (const char* contract : {"Send", "Sync"}) {
        std::vector<BoundInfo> bounds;
        for (const auto& param : typeParams) {
            bounds.push_back(BoundInfo{param, contract, {}});
        }
        const bool holds = sema.typeImplementsContract(type, contract, bounds);
        text += " ";
        text += contract == std::string("Send") ? "send=" : "sync=";
        if (!holds) {
            text += "false";
        } else if (typeParams.empty()) {
            text += "true";
        } else {
            text += "if ";
            for (size_t i = 0; i < typeParams.size(); ++i) {
                if (i != 0) {
                    text += ", ";
                }
                text += typeParams[i] + ": " + contract;
            }
        }
    }
    return text + "\n";
}

} // namespace

namespace {

// HIR dispatch is exhaustive over the AST node kinds sema accepts.
// Reaching a fallback means a node kind was added without its HIR
// lowering; fail loudly as a compiler bug instead of silently
// dropping the declaration/statement/expression from the output.
[[noreturn]] void throwUnhandledHirNode(const char* kind, SourceSpan span) {
    throw DiagnosticError(
        "internal error: unhandled HIR node",
        {Diagnostic("hir",
                    std::string("internal error: HIR has no lowering for this ") +
                        kind +
                        ". This is a compiler bug, not a problem in your "
                        "code; please report it with the source that "
                        "triggered it.",
                    span)});
}

} // namespace

HirEmitter::HirEmitter(const SemanticAnalyzer& sema) : sema(sema) {}

std::string HirEmitter::emit(const ModuleDecl* module) const {
    if (!module) {
        return "hir.module <unknown>\n";
    }

    std::ostringstream out;
    out << "hir.module " << module->name << "\n";

    for (const auto& imp : module->imports) {
        out << "import " << imp.modulePath;
        if (!imp.items.empty()) {
            out << ".{";
            for (size_t i = 0; i < imp.items.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << imp.items[i].name;
                if (!imp.items[i].alias.empty()) {
                    out << " as " << imp.items[i].alias;
                }
            }
            out << "}";
        }
        if (!imp.alias.empty()) {
            out << " as " << imp.alias;
        }
        out << "\n";
    }

    for (const auto& decl : module->declarations) {
        out << emitDecl(decl.get(), 0);
    }

    return out.str();
}

std::string HirEmitter::emitDecl(const Decl* decl, int indent) const {
    if (auto* fn = dynamic_cast<const FnDecl*>(decl)) {
        return emitFn(fn, indent);
    }
    if (auto* shape = dynamic_cast<const ShapeDecl*>(decl)) {
        return emitShape(shape, indent);
    }
    if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl)) {
        return emitChoice(choice, indent);
    }
    if (auto* impl = dynamic_cast<const ImplementsDecl*>(decl)) {
        return emitImplements(impl, indent);
    }
    if (auto* contract = dynamic_cast<const ContractDecl*>(decl)) {
        return emitContract(contract, indent);
    }
    if (auto* stat = dynamic_cast<const StaticDecl*>(decl)) {
        return emitStatic(stat, indent);
    }
    throwUnhandledHirNode("declaration", decl ? decl->span : SourceSpan{});
}

std::string HirEmitter::emitFn(const FnDecl* fn, int indent) const {
    std::ostringstream out;
    const auto* signature = sema.lookupFunctionSignature(fn);

    for (const auto& annotation : fn->annotations) {
        out << indentText(indent) << "hir.annotation "
            << formatAnnotation(annotation) << "\n";
    }
    out << indentText(indent) << (fn->isForeignC ? "hir.foreign c fn " : "hir.fn ")
        << (fn->isShared ? "share " : "") << fn->name
        << formatTypeParams(signature ? signature->typeParams
                                      : fn->typeParams)
        << "(";
    // signature->paramTypes excludes the receiver, so a method's
    // parameters are offset by one against fn->params.
    size_t paramIndex = 0;
    for (size_t i = 0; i < fn->params.size(); ++i) {
        if (i > 0) {
            out << ", ";
        }
        out << fn->params[i].name << ": ";
        if (fn->params[i].isSelf) {
            if (signature && signature->receiverType.has_value()) {
                out << signature->receiverType->describe();
            } else if (fn->params[i].type) {
                out << formatTypeNode(*fn->params[i].type);
            } else {
                out << "<unknown>";
            }
        } else if (signature && paramIndex < signature->paramTypes.size()) {
            // The resolved signature drops the `raw` spelling of a
            // foreign `raw CStr` parameter; it is part of the
            // boundary contract, so HIR keeps it.
            if (fn->params[i].type && fn->params[i].type->isRawForeign) {
                out << "raw ";
            }
            out << signature->paramTypes[paramIndex].describe();
            ++paramIndex;
        } else if (fn->params[i].type) {
            out << formatTypeNode(*fn->params[i].type);
            ++paramIndex;
        } else {
            out << "<unknown>";
            ++paramIndex;
        }
    }
    out << ") -> ";
    out << (signature ? signature->returnType.describe()
                      : (fn->returnType ? formatTypeNode(*fn->returnType)
                                         : std::string("<unknown>")))
        << formatBounds(signature ? signature->bounds
                                  : std::vector<BoundInfo>{})
        << "\n";

    if (fn->body) {
        const ExprStmt* implicitTailExpr = nullptr;
        if (!fn->body->statements.empty()) {
            auto* candidate = dynamic_cast<const ExprStmt*>(fn->body->statements.back().get());
            const auto* candidateType = candidate && candidate->expr ? sema.lookupExprType(candidate->expr.get()) : nullptr;
            const bool isUnitControlStatement = candidateType && candidateType->name == "Unit" && candidate &&
                (dynamic_cast<const IfExpr*>(candidate->expr.get()) || dynamic_cast<const PickExpr*>(candidate->expr.get()));
            if (!isUnitControlStatement) {
                implicitTailExpr = candidate;
            }
        }

        for (const auto& stmt : fn->body->statements) {
            if (implicitTailExpr && stmt.get() == implicitTailExpr) {
                const auto* tailType = implicitTailExpr->expr ? sema.lookupExprType(implicitTailExpr->expr.get()) : nullptr;
                if (tailType && tailType->name == "Never") {
                    out << emitStmt(implicitTailExpr, indent + 1);
                } else {
                    out << indentText(indent + 1) << "return ";
                    if (implicitTailExpr->expr) {
                        out << emitExpr(implicitTailExpr->expr.get());
                    } else {
                        out << "unit";
                    }
                    out << "\n";
                }
            } else {
                out << emitStmt(stmt.get(), indent + 1);
            }
        }
    }
    return out.str();
}

std::string HirEmitter::emitShape(const ShapeDecl* shape, int indent) const {
    std::ostringstream out;
    for (const auto& annotation : shape->annotations) {
        out << indentText(indent) << "hir.annotation "
            << formatAnnotation(annotation) << "\n";
    }
    out << indentText(indent) << "hir." << (shape->isViewShape ? "view_shape " : "shape ")
        << (shape->isShared ? "share " : "") << shape->name;
    if (shape->isViewShape && !shape->scopeParamName.empty()) {
        out << "[" << shape->scopeParamName << "]";
    } else {
        out << formatTypeParams(shape->typeParams);
    }
    out << "\n";
    const auto* info = sema.lookupShape(shape->name);
    if (!info) {
        return out.str();
    }

    for (const auto& fieldName : info->fieldOrder) {
        auto it = info->fields.find(fieldName);
        if (it == info->fields.end()) {
            continue;
        }
        out << indentText(indent + 1)
            << (info->sharedFields.count(fieldName) != 0 ? "share " : "")
            << fieldName << ": " << it->second.describe() << "\n";
    }
    if (!shape->isViewShape) {
        out << formatContractFacts(sema, shape->name, shape->typeParams,
                                   info->derivedContracts, indent + 1);
    }
    return out.str();
}

std::string HirEmitter::emitChoice(const ChoiceDecl* choice, int indent) const {
    std::ostringstream out;
    for (const auto& annotation : choice->annotations) {
        out << indentText(indent) << "hir.annotation "
            << formatAnnotation(annotation) << "\n";
    }
    out << indentText(indent) << "hir.choice "
        << (choice->isShared ? "share " : "") << choice->name
        << formatTypeParams(choice->typeParams) << "\n";
    const auto* info = sema.lookupChoice(choice->name);
    if (!info) {
        return out.str();
    }

    for (const auto& variantName : info->variantOrder) {
        out << indentText(indent + 1) << variantName;
        auto it = info->variants.find(variantName);
        if (it != info->variants.end() && !it->second.payloadTypes.empty()) {
            out << "(";
            for (size_t i = 0; i < it->second.payloadTypes.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << it->second.payloadTypes[i].describe();
            }
            out << ")";
        }
        out << "\n";
    }
    out << formatContractFacts(sema, choice->name, choice->typeParams,
                               info->derivedContracts, indent + 1);
    return out.str();
}

std::string HirEmitter::emitImplements(const ImplementsDecl* impl, int indent) const {
    std::ostringstream out;
    for (const auto& annotation : impl->annotations) {
        out << indentText(indent) << "hir.annotation "
            << formatAnnotation(annotation) << "\n";
    }
    out << indentText(indent) << "hir.implements " << impl->typeName;
    if (!impl->targetArgs.empty()) {
        out << "[";
        for (size_t i = 0; i < impl->targetArgs.size(); ++i) {
            if (i != 0) {
                out << ", ";
            }
            out << formatTypeNode(*impl->targetArgs[i]);
        }
        out << "]";
    }
    if (impl->contractName.has_value()) {
        out << " with " << *impl->contractName;
        if (!impl->contractArgs.empty()) {
            out << "[";
            for (size_t i = 0; i < impl->contractArgs.size(); ++i) {
                if (i != 0) {
                    out << ", ";
                }
                out << formatTypeNode(*impl->contractArgs[i]);
            }
            out << "]";
        }
    }
    // Bounds come from a method signature: every method of the
    // block carries the block's type parameters and bounds.
    bool boundsRendered = false;
    if (!impl->methods.empty()) {
        if (const auto* signature =
                sema.lookupFunctionSignature(impl->methods.front().get())) {
            out << formatBounds(signature->bounds);
            boundsRendered = !signature->bounds.empty();
        }
    }
    if (!boundsRendered && !impl->bounds.empty()) {
        out << " with ";
        for (size_t i = 0; i < impl->bounds.size(); ++i) {
            if (i != 0) {
                out << ", ";
            }
            out << impl->bounds[i].param << ": " << impl->bounds[i].contract;
            if (!impl->bounds[i].contractArgs.empty()) {
                out << "[";
                for (size_t j = 0; j < impl->bounds[i].contractArgs.size(); ++j) {
                    if (j != 0) {
                        out << ", ";
                    }
                    out << formatTypeNode(*impl->bounds[i].contractArgs[j]);
                }
                out << "]";
            }
        }
    }
    out << "\n";
    for (const auto& method : impl->methods) {
        out << emitFn(method.get(), indent + 1);
    }
    return out.str();
}

std::string HirEmitter::emitContract(const ContractDecl* contract, int indent) const {
    std::ostringstream out;
    for (const auto& annotation : contract->annotations) {
        out << indentText(indent) << "hir.annotation "
            << formatAnnotation(annotation) << "\n";
    }
    out << indentText(indent) << "hir.contract "
        << (contract->isShared ? "share " : "") << contract->name
        << formatTypeParams(contract->typeParams) << "\n";
    const auto contractIt = sema.result().contractsByName.find(contract->name);
    if (contractIt != sema.result().contractsByName.end()) {
        for (const auto& methodName : contractIt->second.methodOrder) {
            const auto methodIt = contractIt->second.methods.find(methodName);
            if (methodIt == contractIt->second.methods.end()) {
                continue;
            }
            const FunctionSignature& sig = methodIt->second;
            out << indentText(indent + 1) << "fn " << methodName << "(";
            bool first = true;
            if (sig.receiverType.has_value()) {
                out << "self: " << sig.receiverType->describe();
                first = false;
            }
            // Parameter names live on the declared method; the
            // resolved signature carries only their types.
            const FnDecl* declared = nullptr;
            for (const auto& method : contract->methods) {
                if (method && method->name == methodName) {
                    declared = method.get();
                    break;
                }
            }
            size_t paramIndex = 0;
            for (const auto& paramType : sig.paramTypes) {
                if (!first) {
                    out << ", ";
                }
                first = false;
                if (declared) {
                    size_t seen = 0;
                    for (const auto& param : declared->params) {
                        if (param.isSelf) continue;
                        if (seen == paramIndex && !param.name.empty()) {
                            out << param.name << ": ";
                            break;
                        }
                        ++seen;
                    }
                }
                ++paramIndex;
                out << paramType.describe();
            }
            out << ") -> " << sig.returnType.describe() << "\n";
        }
    }
    return out.str();
}

std::string HirEmitter::emitStatic(const StaticDecl* stat, int indent) const {
    std::ostringstream out;
    for (const auto& annotation : stat->annotations) {
        out << indentText(indent) << "hir.annotation "
            << formatAnnotation(annotation) << "\n";
    }
    out << indentText(indent) << "hir.static "
        << (stat->isShared ? "share " : "") << stat->name << ": "
        << (stat->type ? formatTypeNode(*stat->type)
                        : emitTypeOf(stat->init.get()))
        << " = " << emitExprValue(stat->init.get()) << "\n";
    return out.str();
}

std::string HirEmitter::emitBlock(const BlockStmt* block, int indent) const {
    std::ostringstream out;
    for (const auto& stmt : block->statements) {
        out << emitStmt(stmt.get(), indent);
    }
    return out.str();
}

std::string HirEmitter::emitStmt(const Stmt* stmt, int indent) const {
    std::ostringstream out;
    const std::string pad = indentText(indent);

    if (auto* bind = dynamic_cast<const BindingStmt*>(stmt)) {
        if (bind->tuplePattern) {
            out << pad << "val " << formatPickPattern(bind->tuplePattern.get())
                << " = " << emitExpr(bind->value.get()) << "\n";
            return out.str();
        }

        const auto bindingIt = sema.result().bindingTypes.find(bind);
        out << pad << (bind->isMutable ? "var " : "val ") << bind->name << ": "
            << (bindingIt != sema.result().bindingTypes.end() ? bindingIt->second.describe() : "<unknown>");
        if (bind->value) {
            out << " = " << emitExpr(bind->value.get());
        }
        out << "\n";
        return out.str();
    }

    if (auto* assign = dynamic_cast<const AssignStmt*>(stmt)) {
        out << pad << "assign " << emitExpr(assign->target.get());
        if (assign->op == "=") {
            out << " <- ";
        } else {
            out << " " << assign->op << " ";
        }
        out << emitExpr(assign->value.get()) << "\n";
        return out.str();
    }

    if (auto* returnStmt = dynamic_cast<const ReturnStmt*>(stmt)) {
        out << pad << "return";
        if (returnStmt->value) {
            out << " " << emitExpr(returnStmt->value.get());
        }
        out << "\n";
        return out.str();
    }

    if (auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        if (auto* ifExpr = dynamic_cast<const IfExpr*>(exprStmt->expr.get())) {
            out << pad << "if " << emitExpr(ifExpr->condition.get()) << "\n";
            out << emitBlock(ifExpr->thenBlock.get(), indent + 1);
            if (ifExpr->elseBlock) {
                out << pad << "else\n";
                out << emitBlock(ifExpr->elseBlock.get(), indent + 1);
            }
            return out.str();
        }
        if (auto* pickExpr = dynamic_cast<const PickExpr*>(exprStmt->expr.get())) {
            out << pad << "pick " << emitExpr(pickExpr->value.get()) << "\n";
            for (const auto& branch : pickExpr->branches) {
                out << indentText(indent + 1)
                    << (branch.pattern && !(branch.pattern->kind == PickPatternKind::Binding && branch.tag == "_")
                        ? formatPickPattern(branch.pattern.get())
                        : branch.tag);
                out << "\n" << emitBlock(branch.body.get(), indent + 2);
            }
            return out.str();
        }
        out << pad << "expr " << emitExpr(exprStmt->expr.get()) << "\n";
        return out.str();
    }

    if (auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        out << pad << "if " << emitExpr(ifStmt->condition.get()) << "\n";
        out << emitBlock(ifStmt->thenBlock.get(), indent + 1);
        if (ifStmt->elseBlock) {
            out << pad << "else\n";
            out << emitBlock(ifStmt->elseBlock.get(), indent + 1);
        }
        return out.str();
    }

    if (auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
        out << pad << "loop";
        if (loop->condition) {
            out << " " << emitExpr(loop->condition.get());
        }
        out << "\n";
        out << emitBlock(loop->body.get(), indent + 1);
        return out.str();
    }

    if (auto* scan = dynamic_cast<const ScanStmt*>(stmt)) {
        const auto itemIt = sema.result().scanItemTypes.find(scan);
        out << pad << "scan " << scan->itemName << ": "
            << (itemIt != sema.result().scanItemTypes.end() ? itemIt->second.describe() : "<unknown>");
        if (!scan->indexName.empty()) {
            out << ", " << scan->indexName << ": USize";
        }
        out << " over " << emitExpr(scan->iterable.get()) << "\n";
        out << emitBlock(scan->body.get(), indent + 1);
        return out.str();
    }

    if (auto* scopeStmt = dynamic_cast<const ScopeStmt*>(stmt)) {
        out << pad << "scope " << scopeStmt->name << "\n";
        out << emitBlock(scopeStmt->body.get(), indent + 1);
        return out.str();
    }

    if (auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        out << pad << "pick " << emitExpr(pick->value.get()) << "\n";
        for (const auto& branch : pick->branches) {
            out << indentText(indent + 1)
                << (branch.pattern && !(branch.pattern->kind == PickPatternKind::Binding && branch.tag == "_")
                        ? formatPickPattern(branch.pattern.get())
                        : branch.tag);
            out << "\n";
            out << emitBlock(branch.body.get(), indent + 2);
        }
        return out.str();
    }

    if (auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
        out << pad << (tryStmt->isMutable ? "var " : "val ") << tryStmt->name;
        const auto tryBindingIt = sema.result().tryBindingTypes.find(tryStmt);
        if (tryBindingIt != sema.result().tryBindingTypes.end()) {
            out << ": " << tryBindingIt->second.describe();
        } else if (tryStmt->type) {
            out << ": " << formatTypeNode(*tryStmt->type);
        }
        out << " = try " << emitExpr(tryStmt->expr.get());
        if (tryStmt->autoPropagate) {
            out << "\n";
        } else {
            out << " else " << tryStmt->failName << "\n";
            out << emitBlock(tryStmt->failBlock.get(), indent + 1);
        }
        return out.str();
    }

    if (auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        out << pad << "raw\n";
        out << emitBlock(raw->body.get(), indent + 1);
        return out.str();
    }

    if (auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
        out << pad << "scope " << scope->name << "\n";
        out << emitBlock(scope->body.get(), indent + 1);
        return out.str();
    }

    if (dynamic_cast<const StopStmt*>(stmt)) {
        out << pad << "stop\n";
        return out.str();
    }

    if (dynamic_cast<const SkipStmt*>(stmt)) {
        out << pad << "skip\n";
        return out.str();
    }

    if (auto* block = dynamic_cast<const BlockStmt*>(stmt)) {
        return emitBlock(block, indent);
    }

    throwUnhandledHirNode("statement", stmt ? stmt->span : SourceSpan{});
}

std::string HirEmitter::emitExpr(const Expr* expr) const {
    return emitExprValue(expr) + " : " + emitTypeOf(expr);
}

std::string HirEmitter::emitExprValue(const Expr* expr) const {
    if (!expr) {
        return "<none>";
    }

    std::ostringstream out;

    if (auto* value = dynamic_cast<const IntExpr*>(expr)) {
        out << value->value;
    } else if (auto* value = dynamic_cast<const CharExpr*>(expr)) {
        out << value->value;
    } else if (auto* value = dynamic_cast<const FloatExpr*>(expr)) {
        out << value->value;
    } else if (auto* value = dynamic_cast<const StringExpr*>(expr)) {
        out << '"' << value->value << '"';
    } else if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        out << "(";
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << emitExprValue(tuple->elements[i].get());
        }
        if (tuple->elements.size() == 1) {
            out << ",";
        }
        out << ")";
    } else if (auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        if (array->isSet) {
            out << "set(";
            for (size_t i = 0; i < array->elements.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << emitExprValue(array->elements[i].get());
            }
            out << ")";
        } else if (array->isMap) {
            out << "map{";
            for (size_t i = 0; i + 1 < array->elements.size(); i += 2) {
                if (i > 0) {
                    out << ", ";
                }
                out << emitExprValue(array->elements[i].get()) << ": "
                    << emitExprValue(array->elements[i + 1].get());
            }
            out << "}";
        } else {
            out << (array->isVec ? "vec[" : "[");
            for (size_t i = 0; i < array->elements.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << emitExprValue(array->elements[i].get());
            }
            out << "]";
        }
    } else if (auto* value = dynamic_cast<const BoolExpr*>(expr)) {
        out << (value->value ? "true" : "false");
    } else if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        out << "if " << emitExpr(ifExpr->condition.get()) << " {\n"
            << emitBlock(ifExpr->thenBlock.get(), 1) << "}";
        if (ifExpr->elseBlock) {
            out << " else {\n" << emitBlock(ifExpr->elseBlock.get(), 1) << "}";
        }
    } else if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        out << "pick " << emitExpr(pickExpr->value.get()) << " {\n";
        for (const auto& branch : pickExpr->branches) {
            out << indentText(1)
                << (branch.pattern && !(branch.pattern->kind == PickPatternKind::Binding && branch.tag == "_")
                        ? formatPickPattern(branch.pattern.get())
                        : branch.tag);
            out << " {\n" << emitBlock(branch.body.get(), 2) << indentText(1) << "}\n";
        }
        out << "}";
    } else if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        out << ident->name;
    } else if (auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        if (unary->op.rfind("as:", 0) == 0) {
            out << "(" << emitExprValue(unary->operand.get()) << " as "
                << (unary->castTarget ? formatTypeNode(*unary->castTarget)
                                       : unary->op.substr(3))
                << ")";
        } else {
            out << "(" << unary->op << " " << emitExprValue(unary->operand.get()) << ")";
        }
    } else if (auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        out << "(" << emitExprValue(binary->left.get()) << " " << binary->op << " " << emitExprValue(binary->right.get()) << ")";
    } else if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        out << "ref";
        if (borrow->isMutable) {
            out << " mut";
        }
        if (!borrow->scopeName.empty()) {
            out << "[" << borrow->scopeName << "]";
        }
        out << " " << emitExprValue(borrow->target.get());
    } else if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        out << emitExprValue(index->object.get()) << "[";
        if (index->index && !sema.lookupExprType(index->index.get())) {
            if (auto* tuple = dynamic_cast<const TupleExpr*>(index->index.get())) {
                for (size_t i = 0; i < tuple->elements.size(); ++i) {
                    if (i > 0) {
                        out << ", ";
                    }
                    out << emitExprValue(tuple->elements[i].get());
                }
            } else {
                out << emitExprValue(index->index.get());
            }
        } else {
            out << emitExpr(index->index.get());
        }
        out << "]";
    } else if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        if (auto* callee = dynamic_cast<const IdentExpr*>(call->callee.get());
            callee && callee->name == "__fn_type_args" && !call->args.empty()) {
            out << "fn(";
            for (size_t i = 0; i + 1 < call->args.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << emitExprValue(call->args[i].get());
            }
            out << ") -> " << emitExprValue(call->args.back().get());
            return out.str();
        }
        out << emitExprValue(call->callee.get());
        const auto instantiationIt = sema.result().callInstantiations.find(call);
        if (instantiationIt != sema.result().callInstantiations.end()) {
            out << "[";
            for (size_t i = 0; i < instantiationIt->second.typeArgs.size(); ++i) {
                if (i != 0) {
                    out << ", ";
                }
                out << instantiationIt->second.typeArgs[i].describe();
            }
            out << "]";
        } else if (!call->typeArgs.empty()) {
            out << "[";
            for (size_t i = 0; i < call->typeArgs.size(); ++i) {
                if (i != 0) {
                    out << ", ";
                }
                out << formatTypeNode(*call->typeArgs[i]);
            }
            out << "]";
        }
        out << "(";
        for (size_t i = 0; i < call->args.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << emitExpr(call->args[i].get());
        }
        out << ")";
    } else if (auto* shapeInit = dynamic_cast<const ShapeInitExpr*>(expr)) {
        out << shapeInit->name;
        if (!shapeInit->scopeName.empty()) {
            out << "[" << shapeInit->scopeName << "]";
        }
        out << " {";
        for (size_t i = 0; i < shapeInit->fields.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << shapeInit->fields[i].name << ": " << emitExpr(shapeInit->fields[i].value.get());
        }
        out << "}";
    } else if (auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
        out << (closure->isMove ? "move |" : "|");
        const auto* closureType = sema.lookupExprType(expr);
        for (size_t i = 0; i < closure->params.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << closure->params[i].name;
            if (closure->params[i].type) {
                out << ": " << formatTypeNode(*closure->params[i].type);
            } else if (closureType && closureType->name == "Fn" &&
                       i + 1 < closureType->params.size()) {
                out << ": " << closureType->params[i].describe();
            }
        }
        out << "| captures(";
        for (size_t i = 0; i < closure->captures.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            if (closure->captures[i].isMutable) {
                out << "var ";
            }
            out << closure->captures[i].name;
            if (!closure->captures[i].type.empty()) {
                out << ": " << closure->captures[i].type;
            }
        }
        out << ") ";
        if (closure->bodyBlock) {
            out << "-> {\n" << emitBlock(closure->bodyBlock.get(), 1) << "}";
        } else {
            out << emitExprValue(closure->bodyExpr.get());
        }
    } else if (auto* fstring = dynamic_cast<const FStringExpr*>(expr)) {
        out << "f\"";
        for (const auto& part : fstring->parts) {
            if (part.expr) {
                out << "{" << emitExpr(part.expr.get()) << "}";
            } else {
                for (const char ch : part.text) {
                    if (ch == '{' || ch == '}') {
                        out << ch << ch;
                    } else {
                        out << ch;
                    }
                }
            }
        }
        out << "\"";
    } else if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        out << emitExprValue(member->object.get());
        if (!member->typeArgs.empty()) {
            out << "[";
            for (size_t i = 0; i < member->typeArgs.size(); ++i) {
                if (i != 0) {
                    out << ", ";
                }
                out << formatTypeNode(*member->typeArgs[i]);
            }
            out << "]";
        }
        out << "." << member->member;
    } else {
        throwUnhandledHirNode("expression", expr->span);
    }

    return out.str();
}

std::string HirEmitter::emitTypeOf(const Expr* expr) const {
    const auto* type = sema.lookupExprType(expr);
    return type ? type->describe() : std::string("<unknown>");
}

std::string HirEmitter::indentText(int indent) const {
    return std::string(static_cast<size_t>(indent) * 2, ' ');
}

} // namespace claw::frontend
