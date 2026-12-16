#include "ir/oir/oir_internal.h"

#include <utility>

namespace claw::frontend {

using namespace oir_detail;

OirEmitter::OirEmitter(const SemanticAnalyzer& sema, const OwnershipResult* ownership)
    : sema(sema), ownership(ownership) {}

OirRealm OirEmitter::lowerRealm(const RealmDecl* realm) const {
    OirRealm lowered;
    lowered.name = realm ? realm->name : std::string("<unknown>");
    if (!realm) {
        return lowered;
    }

    for (const auto& decl : realm->declarations) {
        if (auto loweredDecl = lowerDecl(decl.get(), lowered.name)) {
            lowered.decls.push_back(std::move(*loweredDecl));
        }
        if (auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get())) {
            for (const auto& method : impl->methods) {
                std::string fullMethodName = impl->typeName + "." + method->name;
                lowered.decls.push_back(OirDecl{lowerFn(method.get(), lowered.name, fullMethodName)});
            }
        }
    }
    return lowered;
}

std::string OirEmitter::emit(const RealmDecl* realm) const {
    return formatOirRealm(lowerRealm(realm));
}

std::optional<OirDecl> OirEmitter::lowerDecl(const Decl* decl, std::string_view realmName) const {
    if (auto* fn = dynamic_cast<const FnDecl*>(decl)) {
        return OirDecl{lowerFn(fn, realmName)};
    }
    if (auto* shape = dynamic_cast<const ShapeDecl*>(decl)) {
        return OirDecl{lowerShape(shape, realmName)};
    }
    if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl)) {
        return OirDecl{lowerChoice(choice, realmName)};
    }
    if (auto* stat = dynamic_cast<const StaticDecl*>(decl)) {
        return OirDecl{lowerStatic(stat, realmName)};
    }
    return std::nullopt;
}

OirFunction OirEmitter::lowerFn(const FnDecl* fn, std::string_view realmName, std::string_view overrideName) const {
    FunctionLoweringContext context{sema, ownership};
    context.emitter = this;
    context.function.name = !overrideName.empty() ? std::string(overrideName) : (fn ? fn->name : std::string("<unknown>"));
    context.function.linkage = localLinkInfo(realmName, context.function.name, fn && fn->isShared);

    const auto* signature = !overrideName.empty() ? sema.lookupFunctionSignature(std::string(overrideName)) : sema.lookupFunctionSignature(fn);
    if (fn) {
        size_t nonSelfParamIdx = 0;
        for (size_t i = 0; i < fn->params.size(); ++i) {
            ResolvedType paramType;
            if (fn->params[i].isSelf) {
                paramType = signature && signature->receiverType.has_value() 
                    ? signature->receiverType.value() 
                    : makeUnknownType();
            } else {
                paramType = signature && nonSelfParamIdx < signature->paramTypes.size()
                    ? signature->paramTypes[nonSelfParamIdx++]
                    : makeUnknownType();
            }
            const auto layout = computeTypeLayout(paramType, sema.result(), sema.targetSpec());
            context.function.params.push_back(OirParam{
                fn->params[i].name,
                paramType.describe(),
                layout.has_value() ? layout->passKind : AbiPassKind::Unknown});
        }
    }
    const ResolvedType returnType = signature ? signature->returnType : makeUnknownType();
    context.function.returnType = returnType.describe();
    const auto returnLayout = computeTypeLayout(returnType, sema.result(), sema.targetSpec());
    context.function.returnPassKind = returnLayout.has_value() ? returnLayout->passKind : AbiPassKind::Unknown;

    const size_t entryBlockIndex = context.addBlock("entry");
    std::optional<size_t> currentBlockIndex = entryBlockIndex;

    if (fn && fn->body) {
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
            if (!currentBlockIndex.has_value()) {
                break;
            }

            if (implicitTailExpr && stmt.get() == implicitTailExpr) {
                const OirValue value = implicitTailExpr->expr
                    ? lowerExpr(sema, implicitTailExpr->expr.get(), context, *currentBlockIndex)
                    : OirValue{"unit", "Unit", true};
                const auto* valueType = implicitTailExpr->expr ? sema.lookupExprType(implicitTailExpr->expr.get()) : nullptr;
                if (valueType && valueType->name == "Never") {
                    currentBlockIndex = std::nullopt;
                    break;
                }
                appendDropInsts(context, *currentBlockIndex, dropsAtBlockEnd(ownership, fn->body.get()));
                appendInst(context, *currentBlockIndex, OirReturnInst{value});
                currentBlockIndex = std::nullopt;
                break;
            }

            currentBlockIndex = lowerStmt(sema, ownership, stmt.get(), context, *currentBlockIndex, *this);
        }

        if (currentBlockIndex.has_value()) {
            appendDropInsts(context, *currentBlockIndex, dropsAtBlockEnd(ownership, fn->body.get()));
        }
    }

    return std::move(context.function);
}

OirShape OirEmitter::lowerShape(const ShapeDecl* shape, std::string_view realmName) const {
    OirShape lowered;
    lowered.name = shape ? shape->name : std::string("<unknown>");
    lowered.linkage = localLinkInfo(realmName, lowered.name, shape && shape->isShared);
    if (!shape) {
        return lowered;
    }

    const auto* info = sema.lookupShape(shape->name);
    if (!info) {
        return lowered;
    }

    lowered.isViewShape = info->isViewShape;
    lowered.scopeParamName = info->scopeParamName;
    lowered.typeParams = info->typeParams;
    ResolvedType namedType = makeUnknownType();
    namedType.name = shape->name;
    namedType.category = TypeCategory::Owned;
    lowered.layout = computeTypeLayout(namedType, sema.result(), sema.targetSpec());

    for (const auto& fieldName : info->fieldOrder) {
        const auto it = info->fields.find(fieldName);
        if (it == info->fields.end()) {
            continue;
        }
        lowered.fields.push_back(OirShapeField{fieldName, it->second.describe()});
    }
    return lowered;
}

OirChoice OirEmitter::lowerChoice(const ChoiceDecl* choice, std::string_view realmName) const {
    OirChoice lowered;
    lowered.name = choice ? choice->name : std::string("<unknown>");
    lowered.linkage = localLinkInfo(realmName, lowered.name, choice && choice->isShared);
    if (!choice) {
        return lowered;
    }

    const auto* info = sema.lookupChoice(choice->name);
    if (!info) {
        return lowered;
    }

    lowered.typeParams = info->typeParams;
    ResolvedType namedType = makeUnknownType();
    namedType.name = choice->name;
    namedType.category = TypeCategory::Owned;
    lowered.layout = computeTypeLayout(namedType, sema.result(), sema.targetSpec());

    for (const auto& variantName : info->variantOrder) {
        OirChoiceCase item;
        item.name = variantName;
        const auto it = info->variants.find(variantName);
        if (it != info->variants.end()) {
            for (const auto& payloadType : it->second.payloadTypes) {
                item.payloadTypes.push_back(payloadType.describe());
            }
        }
        lowered.cases.push_back(std::move(item));
    }
    return lowered;
}

OirStatic OirEmitter::lowerStatic(const StaticDecl* stat, std::string_view realmName) const {
    OirStatic lowered;
    lowered.name = stat ? stat->name : std::string("<unknown>");
    lowered.link = localLinkInfo(realmName, lowered.name, false);
    
    if (stat && stat->init) {
        lowered.type = exprType(sema, stat->init.get());
        if (auto* intLit = dynamic_cast<IntExpr*>(stat->init.get())) {
            lowered.value = intLit->value;
        } else if (auto* charLit = dynamic_cast<CharExpr*>(stat->init.get())) {
            lowered.value = std::to_string(charLit->value);
        } else if (auto* floatLit = dynamic_cast<FloatExpr*>(stat->init.get())) {
            lowered.value = floatLit->value;
        } else if (auto* strLit = dynamic_cast<StringExpr*>(stat->init.get())) {
            // Same representation as string expressions: quoted literal
            // text, escapes decoded by the backend. Storing the raw inner
            // content here made static escapes print literally.
            lowered.value = quoted(strLit->value);
        } else if (auto* boolLit = dynamic_cast<BoolExpr*>(stat->init.get())) {
            lowered.value = boolLit->value ? "true" : "false";
        } else if (auto* unary = dynamic_cast<UnaryExpr*>(stat->init.get());
                   unary != nullptr && unary->op == "-") {
            if (auto* intLit = dynamic_cast<IntExpr*>(unary->operand.get())) {
                lowered.value = "-" + intLit->value;
            } else if (auto* floatLit = dynamic_cast<FloatExpr*>(unary->operand.get())) {
                lowered.value = "-" + floatLit->value;
            } else {
                lowered.value = "<unknown_init>";
            }
        } else {
            lowered.value = "<unknown_init>";
        }
    } else {
        lowered.type = "<unknown>";
        lowered.value = "<unknown_init>";
    }
    
    return lowered;
}

bool OirEmitter::blockDefinitelyTerminates(const BlockStmt* block) const {
    return blockDefinitelyTerminatesImpl(*this, block);
}

bool OirEmitter::stmtDefinitelyTerminates(const Stmt* stmt) const {
    return stmtDefinitelyTerminatesImpl(*this, stmt);
}

bool OirEmitter::exprDefinitelyTerminates(const Expr* expr) const {
    const auto* type = sema.lookupExprType(expr);
    return type && type->name == "Never";
}

OirProgram buildOirProgram(std::string_view entryRealm, const std::vector<OirUnitView>& units) {
    OirProgram program;
    program.entryRealm = entryRealm.empty() ? std::string("<unknown>") : std::string(entryRealm);
    program.entrySymbol = program.entryRealm + "::main";

    for (const auto& unit : units) {
        if (!unit.realm || !unit.sema) {
            program.realms.push_back(OirRealm{"<unknown>", {}});
            continue;
        }
        OirEmitter emitter(*unit.sema, unit.ownership);
        program.realms.push_back(emitter.lowerRealm(unit.realm));
    }

    program.realms = canonicalizeRealmOrder(std::move(program.realms), program.entryRealm);
    return program;
}

} // namespace claw::frontend
