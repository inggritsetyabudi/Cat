#include "claw_ir/mir/mir_internal.h"
#include "claw_ir/mir/analysis/range_analysis/mir_range_analysis.h"

#include <utility>

namespace claw::frontend {

using namespace mir_detail;

MirEmitter::MirEmitter(const SemanticAnalyzer& sema, const OwnershipResult* ownership)
    : sema(sema), ownership(ownership) {}

MirModule MirEmitter::lowerModule(const ModuleDecl* module) const {
    MirModule lowered;
    lowered.name = module ? module->name : std::string("<unknown>");
    if (!module) {
        return lowered;
    }

    outlinedClosures.clear();
    nextClosureId = 0;
    for (const auto& decl : module->declarations) {
        if (auto loweredDecl = lowerDecl(decl.get(), lowered.name)) {
            lowered.decls.push_back(std::move(*loweredDecl));
        }
        if (auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get())) {
            for (const auto& method : impl->methods) {
                std::string fullMethodName = impl->typeName + "." + method->name;
                lowered.decls.push_back(MirDecl{lowerFn(method.get(), lowered.name, fullMethodName)});
            }
        }
    }
    for (MirFunction& outlined : outlinedClosures) {
        lowered.decls.push_back(MirDecl{std::move(outlined)});
    }
    outlinedClosures.clear();
    // Drop-flag stores are emitted at every owned binding,
    // assignment, and move-out, but only a binding that reaches
    // a conditional drop needs its flag (ratified design decision, 2026-12-22:
    // definite code pays nothing). Remove the rest per function.
    for (MirDecl& decl : lowered.decls) {
        auto* fn = std::get_if<MirFunction>(&decl);
        if (!fn) {
            continue;
        }
        std::unordered_set<std::string> flagged;
        for (const MirBlock& block : fn->blocks) {
            for (const MirInst& inst : block.insts) {
                if (const auto* drop = std::get_if<MirDropInst>(&inst);
                    drop && drop->conditional) {
                    flagged.insert(
                        drop->bindingKey.empty() ? drop->name : drop->bindingKey);
                }
            }
        }
        for (MirBlock& block : fn->blocks) {
            std::erase_if(block.insts, [&](const MirInst& inst) {
                const auto* flag = std::get_if<MirDropFlagInst>(&inst);
                return flag &&
                    !flagged.contains(
                        flag->bindingKey.empty() ? flag->name : flag->bindingKey);
            });
        }
    }
    {
        MirProgram single;
        single.modules.push_back(std::move(lowered));
        mir_analysis::relaxProvenOverflowChecks(single);
        lowered = std::move(single.modules.front());
    }
    return lowered;
}

std::string MirEmitter::emit(const ModuleDecl* module) const {
    return formatMirModule(lowerModule(module));
}

std::optional<MirDecl> MirEmitter::lowerDecl(const Decl* decl, std::string_view moduleName) const {
    if (auto* fn = dynamic_cast<const FnDecl*>(decl)) {
        if (fn->isForeignC) {
            return std::nullopt;
        }
        return MirDecl{lowerFn(fn, moduleName)};
    }
    if (auto* shape = dynamic_cast<const ShapeDecl*>(decl)) {
        return MirDecl{lowerShape(shape, moduleName)};
    }
    if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl)) {
        return MirDecl{lowerChoice(choice, moduleName)};
    }
    if (auto* stat = dynamic_cast<const StaticDecl*>(decl)) {
        return MirDecl{lowerStatic(stat, moduleName)};
    }
    if (dynamic_cast<const ImplementsDecl*>(decl) ||
        dynamic_cast<const ContractDecl*>(decl)) {
        // No MIR declaration of their own: implements methods are
        // lowered beside this call in lowerModule, and a contract
        // is compile-time only.
        return std::nullopt;
    }
    // A declaration kind added without MIR lowering must not vanish
    // silently from the module.
    throwMirInternal(decl ? decl->span : SourceSpan{}, "declaration");
}

MirFunction MirEmitter::lowerFn(const FnDecl* fn, std::string_view moduleName, std::string_view overrideName) const {
    if (!fn) {
        throwMirInternal(SourceSpan{}, "function declaration");
    }
    FunctionLoweringContext context{sema, ownership};
    context.emitter = this;
    context.function.name = !overrideName.empty() ? std::string(overrideName) : fn->name;
    context.function.linkage = localLinkInfo(moduleName, context.function.name, fn && fn->isShared);
    context.function.moduleName = std::string(moduleName);
    if (fn) {
        context.function.spanLine = fn->span.line;
        context.function.spanColumn = fn->span.column;
        context.currentSpan = IrSpan{fn->span.line, fn->span.column};
    }

    const auto* signature = !overrideName.empty() ? sema.lookupFunctionSignature(std::string(overrideName)) : sema.lookupFunctionSignature(fn);
    if (signature) {
        context.function.typeParams = signature->typeParams;
        context.function.bounds = signature->bounds;
        context.function.contractName = signature->contractName;
        context.function.contractIdentity = signature->contractIdentity;
    }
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
            context.function.params.push_back(MirParam{
                fn->params[i].name,
                paramType.describeQualified(),
                layout.has_value() ? layout->passKind : AbiPassKind::Unknown,
                mirPlaceKind(&paramType)});
        }
    }
    const ResolvedType returnType = signature ? signature->returnType : makeUnknownType();
    context.function.returnType = returnType.describeQualified();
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
                const MirValue value = implicitTailExpr->expr
                    ? lowerExpr(sema, implicitTailExpr->expr.get(), context, *currentBlockIndex)
                    : MirValue{"unit", "Unit", true};
                const auto* valueType = implicitTailExpr->expr ? sema.lookupExprType(implicitTailExpr->expr.get()) : nullptr;
                if (valueType && valueType->name == "Never") {
                    currentBlockIndex = std::nullopt;
                    break;
                }
                context.currentSpan =
                    IrSpan{implicitTailExpr->span.line, implicitTailExpr->span.column};
                appendDropInsts(context, *currentBlockIndex, dropsAtBlockEnd(ownership, fn->body.get()));
                MirReturnInst returnInst{value};
                returnInst.plainCopyOut = plainCopyOutReturn(
                    sema, context, implicitTailExpr->expr.get());
                appendInst(context, *currentBlockIndex, std::move(returnInst));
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

MirShape MirEmitter::lowerShape(const ShapeDecl* shape, std::string_view moduleName) const {
    if (!shape) {
        throwMirInternal(SourceSpan{}, "shape declaration");
    }
    MirShape lowered;
    lowered.name = shape->name;
    lowered.linkage = localLinkInfo(moduleName, lowered.name, shape->isShared);

    const auto* info = sema.lookupShape(shape->name);
    if (!info) {
        return lowered;
    }

    lowered.isViewShape = info->isViewShape;
    lowered.scopeParamName = info->scopeParamName;
    lowered.typeParams = info->typeParams;
    lowered.derivedContracts = info->derivedContracts;
    if (!info->isViewShape) {
        ResolvedType factType;
        factType.name = shape->name;
        factType.category = TypeCategory::Owned;
        factType.nominalIdentity = nominalTypeIdentity(moduleName, shape->name);
        for (const auto& param : info->typeParams) {
            ResolvedType arg;
            arg.name = param;
            arg.category = TypeCategory::Owned;
            arg.isGeneric = true;
            factType.params.push_back(arg);
        }
        const auto fact = [&](const char* contract) {
            std::vector<BoundInfo> bounds;
            for (const auto& param : info->typeParams) {
                bounds.push_back(BoundInfo{param, contract, {}});
            }
            if (!sema.typeImplementsContract(factType, contract, bounds)) {
                return std::string("false");
            }
            if (info->typeParams.empty()) {
                return std::string("true");
            }
            std::string text = "if ";
            for (size_t i = 0; i < info->typeParams.size(); ++i) {
                if (i != 0) {
                    text += ", ";
                }
                text += info->typeParams[i] + ": " + contract;
            }
            return text;
        };
        lowered.sendFact = fact("Send");
        lowered.syncFact = fact("Sync");
    }
    ResolvedType namedType = makeUnknownType();
    namedType.name = shape->name;
    namedType.nominalIdentity = nominalTypeIdentity(moduleName, shape->name);
    namedType.category = TypeCategory::Owned;
    lowered.layout = computeTypeLayout(namedType, sema.result(), sema.targetSpec());

    for (const auto& fieldName : info->fieldOrder) {
        const auto it = info->fields.find(fieldName);
        if (it == info->fields.end()) {
            continue;
        }
        lowered.fields.push_back(MirShapeField{fieldName, it->second.describeQualified()});
    }
    return lowered;
}

MirChoice MirEmitter::lowerChoice(const ChoiceDecl* choice, std::string_view moduleName) const {
    if (!choice) {
        throwMirInternal(SourceSpan{}, "choice declaration");
    }
    MirChoice lowered;
    lowered.name = choice->name;
    lowered.linkage = localLinkInfo(moduleName, lowered.name, choice->isShared);

    const auto* info = sema.lookupChoice(choice->name);
    if (!info) {
        return lowered;
    }

    lowered.typeParams = info->typeParams;
    lowered.derivedContracts = info->derivedContracts;
    {
        ResolvedType factType;
        factType.name = choice->name;
        factType.category = TypeCategory::Owned;
        factType.nominalIdentity = nominalTypeIdentity(moduleName, choice->name);
        for (const auto& param : info->typeParams) {
            ResolvedType arg;
            arg.name = param;
            arg.category = TypeCategory::Owned;
            arg.isGeneric = true;
            factType.params.push_back(arg);
        }
        const auto fact = [&](const char* contract) {
            std::vector<BoundInfo> bounds;
            for (const auto& param : info->typeParams) {
                bounds.push_back(BoundInfo{param, contract, {}});
            }
            if (!sema.typeImplementsContract(factType, contract, bounds)) {
                return std::string("false");
            }
            if (info->typeParams.empty()) {
                return std::string("true");
            }
            std::string text = "if ";
            for (size_t i = 0; i < info->typeParams.size(); ++i) {
                if (i != 0) {
                    text += ", ";
                }
                text += info->typeParams[i] + ": " + contract;
            }
            return text;
        };
        lowered.sendFact = fact("Send");
        lowered.syncFact = fact("Sync");
    }
    ResolvedType namedType = makeUnknownType();
    namedType.name = choice->name;
    namedType.nominalIdentity = nominalTypeIdentity(moduleName, choice->name);
    namedType.category = TypeCategory::Owned;
    lowered.layout = computeTypeLayout(namedType, sema.result(), sema.targetSpec());

    for (const auto& variantName : info->variantOrder) {
        MirChoiceCase item;
        item.name = variantName;
        const auto it = info->variants.find(variantName);
        if (it != info->variants.end()) {
            for (const auto& payloadType : it->second.payloadTypes) {
                item.payloadTypes.push_back(payloadType.describeQualified());
            }
        }
        lowered.cases.push_back(std::move(item));
    }
    return lowered;
}

MirStatic MirEmitter::lowerStatic(const StaticDecl* stat, std::string_view moduleName) const {
    if (!stat || !stat->init) {
        // Sema requires a static initializer; a missing one here is
        // a lowering gap, not a placeholder "<unknown_init>".
        throwMirInternal(stat ? stat->span : SourceSpan{}, "static declaration");
    }
    MirStatic lowered;
    lowered.name = stat->name;
    lowered.link = localLinkInfo(moduleName, lowered.name, false);
    lowered.type = exprType(sema, stat->init.get());
    // Sema admits exactly these literal forms (plus Pool.new);
    // anything else reaching here is a lowering gap. The empty
    // tuple is the Unit literal and lowers to the same "unit"
    // value every other Unit expression carries.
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
    } else if (auto* tupleLit = dynamic_cast<TupleExpr*>(stat->init.get());
               tupleLit && tupleLit->elements.empty()) {
        lowered.value = "unit";
    } else if (auto* call = dynamic_cast<CallExpr*>(stat->init.get());
               call && dynamic_cast<MemberExpr*>(call->callee.get()) &&
               dynamic_cast<MemberExpr*>(call->callee.get())->member == "new" &&
               lowered.type.rfind("Pool[", 0) == 0) {
        // Static Pool[T, N] (ratified design decision): zeroed inline
        // storage at a fixed address; take() mints the tag.
        lowered.value = "Pool.new";
    } else if (auto* unary = dynamic_cast<UnaryExpr*>(stat->init.get());
               unary != nullptr && unary->op == "-") {
        if (auto* intLit = dynamic_cast<IntExpr*>(unary->operand.get())) {
            lowered.value = "-" + intLit->value;
        } else if (auto* floatLit = dynamic_cast<FloatExpr*>(unary->operand.get())) {
            lowered.value = "-" + floatLit->value;
        } else {
            throwMirInternal(stat->init->span, "static initializer");
        }
    } else {
        throwMirInternal(stat->init->span, "static initializer");
    }
    return lowered;
}

bool MirEmitter::blockDefinitelyTerminates(const BlockStmt* block) const {
    return blockDefinitelyTerminatesImpl(*this, block);
}

bool MirEmitter::stmtDefinitelyTerminates(const Stmt* stmt) const {
    return stmtDefinitelyTerminatesImpl(*this, stmt);
}

bool MirEmitter::exprDefinitelyTerminates(const Expr* expr) const {
    const auto* type = sema.lookupExprType(expr);
    return type && type->name == "Never";
}

MirProgram buildMirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units) {
    MirProgram program;
    program.entryModule = entryModule.empty() ? std::string("<unknown>") : std::string(entryModule);
    program.entrySymbol = program.entryModule + "::main";

    for (const auto& unit : units) {
        if (!unit.module || !unit.sema) {
            program.modules.push_back(
                MirModule{"<unknown>", unit.sourcePath, {}});
            continue;
        }
        MirEmitter emitter(*unit.sema, unit.ownership);
        MirModule lowered = emitter.lowerModule(unit.module);
        lowered.sourcePath = unit.sourcePath;
        program.modules.push_back(std::move(lowered));
    }

    program.modules = canonicalizeModuleOrder(std::move(program.modules), program.entryModule);
    return program;
}

} // namespace claw::frontend
