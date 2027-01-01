#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

namespace {

// A user type declaration may not reuse a built-in type name: the
// built-in meaning (String, Int32, Vec, ...) would silently change for
// the whole module. The exceptions are an explicit `choice
// Result[T, E]` / `choice Maybe[T]` declaration, which is the tested
// way to spell the built-in outcome choices themselves, and the
// injected `choice ArenaError` itself (exactly the three payload-less
// cases); a user `choice ArenaError` with any other shape is still
// rejected, and spelling the exact built-in changes nothing.
bool isReservedBuiltinTypeDecl(
    const TypeCatalog& typeCatalog,
    const std::string& name,
    const ChoiceDecl* choice) {
    if (!typeCatalog.isBuiltinTypeName(name)) {
        return false;
    }
    if (choice == nullptr) {
        return true;
    }
    if (name == "Result" || name == "Maybe") {
        return false;
    }
    return !((name == "ArenaError" || name == "CStrError") &&
             isBuiltinChoiceTemplateDecl(*choice));
}

std::string reservedBuiltinTypeMessage(const std::string& name, const std::string& kind) {
    return "'" + name + "' is a built-in type name and cannot be redeclared as a " + kind +
        ". Rename it, for example 'My" + name + "', so `" + name +
        "` keeps meaning the built-in type.";
}

// Bare names inside an `implements` target that do not name a known
// type are the block's type parameters: `implements Box[T] ...` is
// generic over T, `implements Box[Int32] ...` is one concrete
// instantiation (PRD section 22 point 2).
void collectImplTypeParams(const TypeNode& node,
                           const TypeCatalog& typeCatalog,
                           const SemanticAnalyzer& sema,
                           std::vector<std::string>& out) {
    if (!node.isTuple && !node.isIntegerConst && node.params.empty() &&
        node.viewKind.empty() && !typeCatalog.isBuiltinTypeName(node.name) &&
        !sema.lookupShape(node.name) && !sema.lookupChoice(node.name) &&
        std::find(out.begin(), out.end(), node.name) == out.end()) {
        out.push_back(node.name);
    }
    for (const auto& param : node.params) {
        collectImplTypeParams(*param, typeCatalog, sema, out);
    }
}

// Node count of a type expression: the measure a nested
// instantiation must strictly shrink by to prove the
// expansion terminates (see NominalExpansion).
std::size_t typeNodeCount(const ResolvedType& type) {
    std::size_t count = 1;
    for (const ResolvedType& param : type.params) {
        count += typeNodeCount(param);
    }
    return count;
}

NominalExpansion expansionOf(const ResolvedType& type) {
    NominalExpansion entry;
    entry.nominal = type.nominalIdentity.empty()
        ? type.name
        : type.nominalIdentity;
    entry.display = type.describeDiagnostic();
    for (const ResolvedType& param : type.params) {
        entry.paramSize += typeNodeCount(param);
    }
    return entry;
}

// The declaration being validated, at its own type
// parameters: `Node[T]` for `shape Node[T]`, so a field
// `Node[Vec[T]]` revisits the nominal with a larger
// argument and is named as the expanding cycle it is,
// while `Wrap[T] { value: T }` never revisits it at all.
NominalExpansion rootExpansion(
    const TypeCatalog& typeCatalog, const std::string& name,
    const std::vector<std::string>& typeParams) {
    NominalExpansion entry;
    const std::string identity = typeCatalog.nominalIdentityFor(name);
    entry.nominal = identity.empty() ? name : identity;
    entry.display = name;
    if (!typeParams.empty()) {
        entry.display += "[";
        for (std::size_t i = 0; i < typeParams.size(); ++i) {
            if (i > 0) {
                entry.display += ", ";
            }
            entry.display += typeParams[i];
        }
        entry.display += "]";
    }
    entry.paramSize = typeParams.size();
    return entry;
}

// The nearest stack entry for the same nominal, if any:
// the expansion parent a revisit must shrink against.
const NominalExpansion* nearestAncestor(
    const std::vector<NominalExpansion>& stack,
    const std::string& nominal) {
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (it->nominal == nominal) {
            return &*it;
        }
    }
    return nullptr;
}

} // namespace

bool SemanticAnalyzer::typeNeedsDrop(
    const ResolvedType& type,
    std::vector<NominalExpansion>& visiting,
    std::unordered_map<std::string, bool>& memo, int& taints) const {
    if (type.isView() || type.name == "Str" || type.name == "Span") {
        return false;
    }
    if (type.isUnknown() || type.isGeneric) {
        return true;
    }
    // Pool[T, N] follows its payload (ratified design decision static decision):
    // classification follows the API, not the inline storage.
    // Array/Maybe/Result/Tuple likewise follow their elements.
    if (type.name == "Pool" || type.name == "Array" ||
        type.name == "Maybe" || type.name == "Result" ||
        type.name == "Tuple") {
        const std::size_t count = type.name == "Pool" || type.name == "Array"
            ? std::min<std::size_t>(type.params.size(), 1)
            : type.params.size();
        for (std::size_t i = 0; i < count; ++i) {
            if (typeNeedsDrop(type.params[i], visiting, memo, taints)) {
                return true;
            }
        }
        return false;
    }
    static const std::unordered_set<std::string> plainTypes = {
        "Bool", "Char", "Unit", "Int8", "Int16", "Int32", "Int64",
        "Int128", "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
        "USize", "Float32", "Float64", "Float128", "Id", "ArenaError", "CStrError",
        "Range"};
    if (plainTypes.contains(type.name)) {
        return false;
    }
    // Heap-owning builtins always have a drop effect, whatever
    // they store: String/Vec/Map/Set/Queue/Arena/Anchor buffers
    // and fn captures must be released exactly once.
    static const std::unordered_set<std::string> dropTypes = {
        "String", "Vec", "Map", "Set", "Queue", "Arena", "Anchor",
        "OwnedCStr", "Fn", "Addr", "RawPtr", "RawMut"};
    if (dropTypes.contains(type.name)) {
        return true;
    }
    // Memoized per top-level query: a two-field generic
    // (`Pair[T] { a: T, b: T }` nested) reaches the same
    // subterm through both fields, and re-walking it per
    // field cost 2^depth. A result that depended on the
    // cycle/budget guard below is tainted and never
    // memoized, because the same type under a different
    // expansion stack could answer differently.
    const std::string memoKey = type.describeQualified();
    if (const auto found = memo.find(memoKey); found != memo.end()) {
        return found->second;
    }
    const int taintsBefore = taints;
    const NominalExpansion entry = expansionOf(type);
    if (const NominalExpansion* ancestor =
            nearestAncestor(visiting, entry.nominal);
        ancestor && entry.paramSize >= ancestor->paramSize) {
        // A revisit whose arguments do not shrink is a
        // layout cycle (direct, or expanding like
        // `Node[T] { next: Node[Vec[T]] }`): layout
        // validation names it, and the drop answer stays
        // conservative instead of expanding forever. A
        // shrinking revisit is a finite nested
        // instantiation (`Wrap[Wrap[String]]`) and must
        // still reach the owned payload, or a static
        // `Pool[Wrap[Wrap[String]], N]` would slip past
        // the no-drop rule for statics.
        ++taints;
        return true;
    }
    if (visiting.size() >= 128) {
        ++taints;
        return true;
    }
    visiting.push_back(entry);
    bool needs = false;
    std::unordered_map<std::string, ResolvedType> bindings;
    if (const ShapeInfo* shape = lookupShapeForType(type)) {
        // A `Drop` shape needs drop however plain its fields:
        // the user drop is an effect a static (never dropped)
        // cannot honour.
        if (!shape->isViewShape &&
            satisfiesContract(type, "Drop", {}, currentBounds,
                              "builtin::Drop")) {
            needs = true;
        }
        for (std::size_t i = 0; i < shape->typeParams.size() &&
                                i < type.params.size(); ++i) {
            bindings[shape->typeParams[i]] = type.params[i];
        }
        for (const std::string& field : shape->fieldOrder) {
            const auto it = shape->fields.find(field);
            if (it != shape->fields.end() &&
                typeNeedsDrop(substituteType(it->second, bindings), visiting, memo, taints)) {
                needs = true;
                break;
            }
        }
    } else if (const ChoiceInfo* choice = lookupChoiceForType(type)) {
        for (std::size_t i = 0; i < choice->typeParams.size() &&
                                i < type.params.size(); ++i) {
            bindings[choice->typeParams[i]] = type.params[i];
        }
        for (const std::string& variant : choice->variantOrder) {
            const auto it = choice->variants.find(variant);
            if (it == choice->variants.end()) {
                continue;
            }
            for (const ResolvedType& payload : it->second.payloadTypes) {
                if (typeNeedsDrop(substituteType(payload, bindings), visiting, memo, taints)) {
                    needs = true;
                    break;
                }
            }
            if (needs) {
                break;
            }
        }
    } else {
        // An unresolved nominal type cannot prove it is plain.
        needs = true;
    }
    visiting.pop_back();
    if (taints == taintsBefore) {
        memo[memoKey] = needs;
    }
    return needs;
}

void SemanticAnalyzer::declareTopLevel(const ModuleDecl* module) {
    for (const auto& decl : module->declarations) {
        if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                continue;
            }
            if (shape->isViewShape) {
                typeCatalog.registerViewShapeName(shape->name, shape->scopeParamName);
            } else {
                typeCatalog.registerShapeName(shape->name, shape->typeParams.size());
            }
            typeCatalog.registerNominalIdentity(shape->name, nominalTypeIdentity(module->name, shape->name));
            // View shapes are local types too: their literals and
            // implementations belong to this module exactly like
            // an ordinary shape's (ratified design decision, 2026-12-22: no view
            // exemption from literal locality).
            analysisResult.localTypeNames.insert(shape->name);
            if (shape->isShared) {
                analysisResult.localSharedTypeNames.insert(shape->name);
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                continue;
            }
            typeCatalog.registerChoiceName(choice->name, choice->typeParams.size());
            if (!isBuiltinChoiceTemplateDecl(*choice)) {
                analysisResult.localTypeNames.insert(choice->name);
                if (choice->isShared) {
                    analysisResult.localSharedTypeNames.insert(choice->name);
                }
                typeCatalog.registerNominalIdentity(
                    choice->name, nominalTypeIdentity(module->name, choice->name));
            }
        }
    }

    for (const auto& decl : module->declarations) {
        auto sym = std::make_shared<Symbol>();

        if (auto* fn = dynamic_cast<FnDecl*>(decl.get())) {
            sym->name = fn->name;
            sym->kind = SymbolKind::Function;
            sym->isExternal = fn->isForeignC;
            sym->type = makeUnknownType(fn->name);
            if (!scopes.define(fn->name, sym)) {
                reportError(spanOr(fn->nameSpan, fn->span),
                            "Duplicate declaration: " + fn->name +
                                ". Hint: '" + fn->name +
                                "' is already declared in this module; rename "
                                "one of them, or remove the duplicate. Cat has "
                                "no overloading, so one name means one function.", "CAT0105");
            }
        } else if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                reportError(shape, reservedBuiltinTypeMessage(shape->name, "shape"), "CAT0105");
                continue;
            }
            sym->name = shape->name;
            sym->kind = SymbolKind::Shape;
            sym->type = makeOwnedType(shape->name);
            if (!scopes.define(shape->name, sym)) {
                reportError(spanOr(shape->nameSpan, shape->span),
                            "Duplicate type declaration: " + shape->name +
                                ". Hint: '" + shape->name +
                                "' is already declared in this module; rename "
                                "one of them, or remove the duplicate.", "CAT0105");
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                reportError(choice, reservedBuiltinTypeMessage(choice->name, "choice"), "CAT0105");
                continue;
            }
            sym->name = choice->name;
            sym->kind = SymbolKind::Choice;
            sym->type = makeOwnedType(choice->name);
            if (!scopes.define(choice->name, sym)) {
                reportError(spanOr(choice->nameSpan, choice->span),
                            "Duplicate type declaration: " + choice->name +
                                ". Hint: '" + choice->name +
                                "' is already declared in this module; rename "
                                "one of them, or remove the duplicate.", "CAT0105");
            }
        } else if (auto* stat = dynamic_cast<StaticDecl*>(decl.get())) {
            sym->name = stat->name;
            sym->kind = SymbolKind::Variable;
            sym->isStatic = true;
            sym->compat = stat->compatMetadata();
            sym->type = makeUnknownType(stat->name);
            if (!scopes.define(stat->name, sym)) {
                reportError(spanOr(stat->nameSpan, stat->span),
                            "Duplicate static declaration: " + stat->name +
                                ". Hint: '" + stat->name +
                                "' is already declared in this module; rename "
                                "one of them, or remove the duplicate.", "CAT0105");
            }
        } else if (auto* contract = dynamic_cast<ContractDecl*>(decl.get())) {
            if (isBuiltinContractName(contract->name)) {
                reportError(
                    contract,
                    "'" + contract->name +
                        "' is a builtin stdlib contract and cannot be "
                        "redeclared. Hint: implement it with `implements "
                        "YourType with " + contract->name +
                        " { ... }`" +
                        (contract->name == "Show" || contract->name == "Default"
                             ? " or derive it with `@derive(" + contract->name + ")`"
                             : std::string{}) +
                        ", or choose a different contract name.", "CAT0105");
                continue;
            }
            if (isReservedBuiltinTypeDecl(typeCatalog, contract->name, nullptr)) {
                reportError(contract, reservedBuiltinTypeMessage(contract->name, "contract"), "CAT0105");
                continue;
            }
            analysisResult.localContractNames.insert(contract->name);
            sym->name = contract->name;
            sym->kind = SymbolKind::Contract;
            sym->type = makePlainType(contract->name);
            if (!scopes.define(contract->name, sym)) {
                reportError(spanOr(contract->nameSpan, contract->span),
                            "Duplicate contract declaration: " + contract->name +
                                ". Hint: '" + contract->name +
                                "' is already declared in this module; rename "
                                "one of them, or remove the duplicate.", "CAT0105");
            }
        }
    }
}

void SemanticAnalyzer::resolveTopLevelTypes(const ModuleDecl* module) {
    // Static Pool drop checks run after this loop, when every
    // shape/choice declaration has been analyzed regardless of
    // declaration order.
    std::vector<std::pair<const StaticDecl*, ResolvedType>> pendingStaticPools;
    for (const auto& decl : module->declarations) {
        if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (!isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                analyzeShapeDecl(shape);
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (!isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                analyzeChoiceDecl(choice);
            }
        } else if (auto* stat = dynamic_cast<StaticDecl*>(decl.get())) {
            auto sym = lookupSymbol(stat->name);
            if (sym) {
                sym->type = resolveTypeNode(stat->type.get(), {});
                if (sym->type.name == "Array") {
                    reportError(stat, "Global fixed Array values are out of scope; Array is supported only as a local or function value.", "CAT0111");
                } else if (sym->type.name == "Pool" && sym->type.viewKind.empty()) {
                    // Static Pool (ratified design decision, 2026-12-21): a
                    // fixed address with no heap. The drop rule for
                    // statics is unchanged -- a static may not have
                    // a drop effect, because panic/abort and
                    // never-ending embedded programs cannot honour
                    // a drop-at-exit promise -- but Pool[T, N]'s
                    // drop need follows T, so Pool[Node, N] with a
                    // plain Node is admitted and Pool[String, N]
                    // stays rejected. Exclusive access is only
                    // through take(); see sema_calls.
                    pendingStaticPools.emplace_back(stat, sym->type);
                } else {
                    // Static whitelist (maturity K15): exactly the scalar
                    // types both native backends materialize. Anything
                    // else (String, shape, collection, Float128) is
                    // rejected here with a span instead of passing
                    // check and failing, or silently becoming 0 in the
                    // text backend.
                    static const std::unordered_set<std::string> supportedStaticTypes = {
                        "Bool", "Char", "Str", "Unit",
                        "Int8", "Int16", "Int32", "Int64", "Int128",
                        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
                        "Float32", "Float64"};
                    if (!sym->type.isUnknown() && sym->type.viewKind.empty() &&
                        !supportedStaticTypes.contains(sym->type.name)) {
                        reportError(
                            stat,
                            "Static '" + stat->name + "' type '" + sym->type.describeDiagnostic() +
                                "' is not a supported static type (supported: Bool, Char, Str, Unit, "
                                "integer widths, USize, Float32, Float64, and Pool[T, N] "
                                "whose payload needs no drop).", "CAT0111");
                    }
                }
            }
            if (stat->init) {
                const ResolvedType initType = analyzeExpr(stat->init.get(), sym ? &sym->type : nullptr);
                if (containsRawBorrowType(initType) ||
                    (sym && containsRawBorrowType(sym->type))) {
                    reportError(
                        stat->init.get(),
                        rawBorrowConfinementMessage(
                            "be stored in a static"),
                        "CAT0115");
                }
                if (sym && !canAssignType(initType, sym->type)) {
                    reportError(stat->init.get(), "Static initializer type mismatch: expected " + sym->type.describeDiagnosticWithOrigin() + ", got " + initType.describeDiagnosticWithOrigin() + "." + mismatchHint(sym->type, initType, "change the declared type of '" + stat->name + "'"), "CAT0111");
                }
                const bool isPoolStatic = sym && sym->type.name == "Pool" &&
                    sym->type.viewKind.empty();
                bool isLiteral = dynamic_cast<IntExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<FloatExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<StringExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<CharExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<BoolExpr*>(stat->init.get()) != nullptr ||
                                 (dynamic_cast<TupleExpr*>(stat->init.get()) != nullptr &&
                                  dynamic_cast<TupleExpr*>(stat->init.get())->elements.empty());
                if (!isLiteral) {
                    // A negated numeric literal is still a literal
                    // (maturity K9): `static x: Int32 = -1`.
                    if (const auto* unary = dynamic_cast<UnaryExpr*>(stat->init.get());
                        unary != nullptr && unary->op == "-" &&
                        (dynamic_cast<IntExpr*>(unary->operand.get()) != nullptr ||
                         dynamic_cast<FloatExpr*>(unary->operand.get()) != nullptr)) {
                        isLiteral = true;
                    }
                }
                if (isPoolStatic) {
                    // The one admitted Pool initializer is the
                    // empty constructor spelled with the declared
                    // type; storage starts zeroed and take()
                    // mints the identity tag.
                    const auto* call = dynamic_cast<CallExpr*>(stat->init.get());
                    const auto* member = call
                        ? dynamic_cast<MemberExpr*>(call->callee.get())
                        : nullptr;
                    const bool isPoolNew = member && member->member == "new" &&
                        call->args.empty() &&
                        canAssignType(initType, sym->type);
                    if (!isPoolNew) {
                        reportError(
                            stat->init.get(),
                            "Static Pool initializer must be `" +
                                sym->type.describeDiagnostic() +
                                ".new()`. Hint: a static pool starts empty; "
                                "fill it through the exclusive handle from `" +
                                stat->name + ".take()`.", "CAT0111");
                    }
                } else if (!isLiteral) {
                    reportError(stat->init.get(), "Static variable initializer must be a compile-time literal expression.", "CAT0111");
                }
            } else {
                reportError(stat, "Static variable requires an initializer.", "CAT0111");
            }
        } else if (auto* contract = dynamic_cast<ContractDecl*>(decl.get())) {
            if (isBuiltinContractName(contract->name) ||
                isReservedBuiltinTypeDecl(typeCatalog, contract->name, nullptr)) {
                continue;
            }
            ContractInfo info;
            info.compat = contract->compatMetadata();
            info.name = contract->name;
            info.identity = currentModuleName + "::" + contract->name;
            info.typeParams = contract->typeParams;
            // `Self` names the implementing type in contract
            // method signatures; resolveTypeNode rejects it
            // everywhere outside contract/implements context.
            const bool previousSelfTypeAllowed = selfTypeAllowed;
            selfTypeAllowed = true;
            for (const auto& method : contract->methods) {
                FunctionSignature sig;
                sig.compat = method->compatMetadata();
                std::unordered_set<std::string> typeParams;
                for (const auto& param : contract->typeParams) {
                    typeParams.insert(param);
                }
                for (const auto& param : method->params) {
                    if (param.isSelf) {
                        std::string vk = param.type ? param.type->viewKind : "";
                        ResolvedType selfType;
                        if (!vk.empty()) {
                            selfType = asViewType(makeOwnedType("Self"), vk);
                        } else {
                            selfType = makeOwnedType("Self");
                        }
                        sig.receiverType = selfType;
                    } else {
                        const ResolvedType paramType = resolveTypeNode(param.type.get(), typeParams);
                        sig.paramTypes.push_back(paramType);
                    }
                }
                sig.returnType = method->returnType ? resolveTypeNode(method->returnType.get(), typeParams) : makePlainType("Unit");
                if (isRefMutSpanType(sig.returnType)) {
                    // Contract-only writable-Span spelling
                    // (2026-12-27, option A): the caller
                    // receives the plain Span, proven
                    // writable by the obligation every
                    // implementation is checked against.
                    // Any other `ref mut` return keeps the
                    // old CAT0114 rule at the
                    // implementation.
                    sig.returnType = plainSpanType(sig.returnType);
                    sig.contractRefMutSpanReturn = true;
                    sig.viewReturnProvenWritableSpan = true;
                    sig.contractName = contract->name;
                    sig.contractIdentity = info.identity;
                }
                populateFunctionScopeMetadata(sig);
                // A contract method has no body here, so its
                // borrow source is the conservative signature
                // derivation: forwarding `h.view()` through a
                // generic bound keeps the receiver borrowed,
                // exactly what any implementation may do.
                deriveConservativeViewReturnSource(sig);
                if (info.methods.contains(method->name)) {
                    reportError(method.get(),
                                "Duplicate method '" + method->name + "' in contract '" +
                                    contract->name +
                                    "'. Hint: keep one declaration of '" + method->name +
                                    "'; contracts cannot overload a method name.", "CAT0105");
                    continue;
                }
                info.methods[method->name] = sig;
                info.methodOrder.push_back(method->name);
                // Also register contract method signature for type-checking
                analysisResult.contractMethods[contract->name + "." + method->name] = sig;
            }
            selfTypeAllowed = previousSelfTypeAllowed;
            analysisResult.contractsByName[contract->name] = info;
        }
    }

    // `@derive(Show, Default)` implementations register before the
    // manual `implements` blocks below, so a manual block for the
    // same (type, contract) pair meets the overlap check.
    registerDerives(module);

    for (const auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<FnDecl*>(decl.get())) {
            FunctionSignature signature;
            signature.typeParams = fn->typeParams;
            signature.bounds = resolveBounds(
                fn->bounds, fn->typeParams, fn->span,
                "generic function '" + fn->name + "'");
            if (!fn->bounds.empty() && fn->typeParams.empty()) {
                reportError(
                    fn,
                    "Function '" + fn->name +
                        "' declares contract bounds but no type "
                        "parameters. Hint: declare the parameter in "
                        "brackets, for example `fn " + fn->name +
                        "[T](value: T) with T: Show`, or drop the `with` "
                        "clause.", "CAT0109");
            }
            if (fn->name == "main" && !fn->typeParams.empty()) {
                reportError(
                    fn,
                    "`main` cannot be generic: the entry point takes no "
                    "type parameters. Hint: move the generic logic into "
                    "a helper `fn` and call it from `main` with a "
                    "concrete type.", "CAT0111");
            }
            std::unordered_set<std::string> typeParams(
                fn->typeParams.begin(), fn->typeParams.end());

            // `foreign c` signatures (PRD section 22.6) are the only
            // typed external contract, raw-only: calls are legal only
            // inside `raw { }`, behind a safe wrapper. The supported
            // signature types are the boundary proven at admission:
            // scalars (Int32/Int64/UInt32/UInt64/USize/Float32/
            // Float64) in both directions, Unit return, and
            // confined raw borrow parameters -- `raw CStr` from
            // `text.as_c_str()` (ratified design decision,
            // 2026-12-26) and `raw Bytes` / `raw MutBytes` from
            // `as_bytes()` / `as_mut_bytes()`, one Cat argument
            // expanding to the C pointer+length pair so the
            // length cannot be lied about. A raw borrow return
            // stays rejected by name (ownership/nullability of a
            // returned C buffer are not decided), as do callbacks
            // and variadics; anything else is rejected by name
            // here instead of inventing an unproven C ABI (Bool,
            // Char and small integers need extension attributes,
            // aggregates have no proven C layout).
            const bool previousInForeignSignature = inForeignSignature;
            inForeignSignature = fn->isForeignC;
            static const std::unordered_set<std::string> foreignScalarTypes = {
                "Int32", "Int64", "UInt32", "UInt64", "USize",
                "Float32", "Float64"};
            const auto validateForeignType = [&](const TypeNode* node,
                                                 const ResolvedType& type,
                                                 bool isReturn) {
                if (!fn->isForeignC || type.isUnknown()) {
                    return;
                }
                if (isRawBorrowTypeName(type.name)) {
                    if (!isReturn && node && node->isRawForeign) {
                        // The proven borrowed-buffer direction:
                        // produced by `as_c_str()` / `as_bytes()` /
                        // `as_mut_bytes()` and confined by sema to
                        // this argument position.
                        return;
                    }
                    reportError(
                        node ? node->span : fn->span,
                        isReturn
                            ? "Foreign function '" + fn->name +
                                  "' return type `raw " + type.name +
                                  "` is rejected by name: a buffer "
                                  "returned from foreign code has no "
                                  "decided ownership, nullability or "
                                  "freeing rule, so it cannot be "
                                  "stored or read safely. Hint: "
                                  "return a scalar (for example a "
                                  "length or status) from the C "
                                  "function, and pass Cat storage in "
                                  "as a `raw " + type.name +
                                  "` parameter borrowed with "
                                  "`as_c_str()` / `as_bytes()` / "
                                  "`as_mut_bytes()`."
                            : "Foreign function '" + fn->name +
                                  "' parameter type `" + type.name +
                                  "` must be spelled `raw " +
                                  type.name +
                                  "`: it is a borrowed raw buffer, "
                                  "produced only by `as_c_str()` / "
                                  "`as_bytes()` / `as_mut_bytes()` "
                                  "at the call site. Hint: write "
                                  "`fn " + fn->name + "(buf: raw " +
                                  type.name +
                                  ")` and pass the produced borrow "
                                  "inside `raw { }`.",
                        "CAT0115");
                    return;
                }
                if (isReturn && type.name == "Unit" && type.viewKind.empty()) {
                    return;
                }
                if (type.viewKind.empty() && type.params.empty() &&
                    foreignScalarTypes.contains(type.name)) {
                    return;
                }
                reportError(
                    node ? node->span : fn->span,
                    "Foreign function '" + fn->name + "' " +
                        (isReturn ? std::string("return") : std::string("parameter")) +
                        " type '" + type.describeDiagnostic() +
                        "' is not a supported `foreign c` type yet " +
                        "(supported: Int32, Int64, UInt32, UInt64, USize, " +
                        "Float32, Float64" +
                        (isReturn ? ", or no return type for Unit; "
                                    "`raw CStr` / `raw Bytes` / "
                                    "`raw MutBytes` are "
                                    "parameter-only borrows and are "
                                    "rejected as returns"
                                  : ", a borrowed `raw CStr` from "
                                    "`as_c_str()`, and borrowed "
                                    "`raw Bytes` / `raw MutBytes` "
                                    "from `as_bytes()` / "
                                    "`as_mut_bytes()` (pointer and "
                                    "length travel together, so no "
                                    "separate count parameter)") +
                        (type.name == "Fn" || type.describe().starts_with("fn(")
                             ? "). Hint: C callbacks are staged: the "
                               "trampoline, capture environment, "
                               "reentrancy and panic-unwind rules across "
                               "the C boundary are not decided yet, so no "
                               "`fn(...)` value can cross `foreign c` "
                               "today; invert the loop into Cat and call "
                               "scalar foreign functions from it instead."
                             : "). Hint: convert at the safe wrapper "
                               "boundary, for example pass an Int32 length "
                               "instead of a String."),
                    "CAT0115");
            };

            for (const auto& param : fn->params) {
                const ResolvedType paramType = resolveTypeNode(param.type.get(), typeParams);

                validateForeignType(param.type.get(), paramType, false);
                signature.paramTypes.push_back(paramType);
            }

            signature.returnType = fn->returnType
                ? resolveTypeNode(fn->returnType.get(), typeParams)
                : makePlainType("Unit");
            validateForeignType(fn->returnType.get(), signature.returnType, true);
            inForeignSignature = previousInForeignSignature;
            populateFunctionScopeMetadata(signature);
            if (!fn->isForeignC) {
                // Seed the conservative every-borrow-input
                // may-set so recursive and forward-referenced
                // calls guard every candidate until body
                // analysis proves the exact subset. A foreign
                // body is not safe-checked and stays unknown.
                deriveConservativeViewReturnSource(signature);
            }
            signature.compat = fn->compatMetadata();
            if (fn->isForeignC) {
                if (fn->name == "main") {
                    reportError(
                        spanOr(fn->nameSpan, fn->span),
                        "`main` cannot be declared in `foreign c`: the "
                        "entry point is a Cat function. Hint: declare "
                        "`fn main()` in Cat and call foreign functions "
                        "from it through a safe wrapper.", "CAT0111");
                }
                signature.isExternal = true;
                signature.externalInfo = ExternalCallableInfo{
                    "", "c", fn->name};
            } else {
                signature.identity = currentModuleName + "::" + fn->name;
            }

            if (fn->name == "main") {
                // The entry signature is validated here so `claw check`
                // does not green-light a program `claw build` must reject.
                const bool validReturn = signature.returnType.viewKind.empty() &&
                    (signature.returnType.name == "Unit" ||
                     signature.returnType.name == "Int32");
                if (!signature.paramTypes.empty() || !validReturn) {
                    std::string params;
                    for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
                        if (i != 0) {
                            params += ", ";
                        }
                        params += signature.paramTypes[i].describeDiagnostic();
                    }
                    reportError(
                        spanOr(fn->nameSpan, fn->span),
                        "`main` must take no parameters and return Unit or Int32. Got `main(" +
                            params + ") -> " + signature.returnType.describeDiagnostic() +
                            "`. Hint: move inputs into a helper function called from `main`, "
                            "and return an exit code as Int32 or nothing (Unit).", "CAT0111");
                }
            }

            analysisResult.functionSignatures[fn] = signature;
            analysisResult.functionsByName[fn->name] = signature;
        } else if (auto* impl = dynamic_cast<ImplementsDecl*>(decl.get())) {
            // Generic implements and the orphan rule (PRD section
            // 13): an implementation is allowed only in the module
            // that defines the type or the module that defines the
            // contract. Importing a `share contract` does not make
            // this module the contract's module. A builtin type
            // may implement a local contract, and a local type may
            // implement a builtin or imported contract, but
            // `implements Vec[T] with Show` (both foreign) is an
            // orphan implementation and is rejected; a wrapper
            // shape is the way to implement a foreign contract for
            // a foreign type.
            // A generated `@constructor` block names its own
            // shape as the target: not a user use of a dated
            // API (restored after the method loop below).
            const std::string previousCompatSuppressed =
                compatSuppressedTypeName;
            for (const auto& method : impl->methods) {
                if (method->isGeneratedConstructor) {
                    compatSuppressedTypeName = impl->typeName;
                }
            }
            std::vector<std::string> implTypeParams;
            for (const auto& arg : impl->targetArgs) {
                collectImplTypeParams(*arg, typeCatalog, *this, implTypeParams);
            }
            const std::unordered_set<std::string> implParamSet(
                implTypeParams.begin(), implTypeParams.end());
            std::vector<ResolvedType> targetArgs;
            for (const auto& arg : impl->targetArgs) {
                targetArgs.push_back(resolveTypeNode(arg.get(), implParamSet));
            }
            ResolvedType targetType;
            {
                auto targetNode = std::make_unique<TypeNode>();
                targetNode->span = impl->span;
                targetNode->name = impl->typeName;
                for (const auto& arg : impl->targetArgs) {
                    targetNode->params.push_back(cloneTypeNode(*arg));
                }
                targetType = resolveTypeNode(targetNode.get(), implParamSet);
            }
            const bool builtinTarget = typeCatalog.isBuiltinTypeName(impl->typeName);
            const bool localType =
                analysisResult.localTypeNames.contains(impl->typeName);
            const bool knownTarget = builtinTarget ||
                lookupShape(impl->typeName) || lookupChoice(impl->typeName);
            if (!knownTarget) {
                reportError(impl,
                            "Unknown type '" + impl->typeName +
                                "' in implements declaration. Hint: declare `shape " +
                                impl->typeName + " { ... }` (or import it) before " +
                                "implementing methods for it.", "CAT0102");
            }
            std::vector<BoundInfo> implBounds = resolveBounds(
                impl->bounds, implTypeParams, impl->span,
                "implements block for '" + impl->typeName + "'");
            if (!impl->bounds.empty() && implTypeParams.empty()) {
                reportError(
                    impl,
                    "This implements block declares contract bounds but "
                    "no type parameters. Hint: write the parameter in "
                    "the target, for example `implements " + impl->typeName +
                    "[T] with Show with T: Show { ... }`, or drop the "
                    "bound clause.", "CAT0109");
            }
            if (impl->contractName.has_value()) {
                const std::string& contractName = *impl->contractName;
                if (const auto contractIt =
                        analysisResult.contractsByName.find(contractName);
                    contractIt != analysisResult.contractsByName.end()) {
                    // Implementing a dated contract is a use of it.
                    checkCompatUse(impl->span, contractName,
                                   contractIt->second.compat);
                }
                if (contractName == "Drop" &&
                    !(localType && lookupShape(impl->typeName) &&
                      !lookupShape(impl->typeName)->isViewShape)) {
                    // Only a normal shape defined in this module
                    // may implement `Drop`: the compiler calls
                    // `drop` exactly once per owned value, so a
                    // choice, a view shape (borrowed fields), a
                    // builtin type, or an imported type cannot
                    // carry it. A payload/field that is itself
                    // a `Drop` shape still drops through the
                    // aggregate glue.
                    reportError(
                        impl,
                        "Only a shape can implement `Drop`, and "
                        "only in the module that defines it: '" +
                            impl->typeName +
                            "' is not a shape defined in this "
                            "module. Hint: wrap the value in your "
                            "own shape and write `implements "
                            "YourShape with Drop { fn drop(self: "
                            "ref mut) { ... } }` in the module "
                            "that defines `YourShape`.", "CAT0109");
                } else if (contractName == "Send" || contractName == "Sync") {
                    reportError(
                        impl,
                        "'" + contractName +
                            "' cannot be implemented by hand: it is "
                            "derived automatically from the contents of '" +
                            impl->typeName +
                            "'. Hint: remove this implements block; a "
                            "bound `T: " + contractName +
                            "` already sees the derived fact, and a type "
                            "that must not cross threads keeps the "
                            "offending part out of its fields.", "CAT0109");
                } else if (!localType &&
                           !analysisResult.localContractNames.contains(contractName)) {
                    reportError(
                        impl,
                        "Orphan implementation: neither type '" +
                            impl->typeName + "' nor contract '" +
                            contractName +
                            "' is defined in this module, so this "
                            "module cannot implement '" + contractName +
                            "' for '" + targetType.describeDiagnostic() +
                            "'. Hint: move the implementation to the "
                            "module that defines '" + impl->typeName +
                            "' or '" + contractName +
                            "', or wrap the value in your own shape "
                            "and implement '" + contractName +
                            "' for the wrapper.", "CAT0109");
                }
            } else if (knownTarget && !localType && !builtinTarget) {
                // Inherent methods belong to the defining module:
                // adding them to an imported shape from another
                // module is an orphan implementation, the inherent
                // counterpart of the contract orphan rule above.
                // Without this, the block silently gained access to
                // the shape's private surface through `self`.
                reportError(impl,
                            "Orphan implementation: inherent methods for '" +
                                impl->typeName +
                                "' can only be declared in its defining "
                                "module. Hint: move this block there, call "
                                "a `share fn` method the shape already "
                                "offers, or wrap the value in your own "
                                "shape and implement methods on that.", "CAT0109");
            } else if (builtinTarget) {
                // Inherent methods on a builtin type would be
                // silently shadowed by the builtin method.
                reportError(impl,
                            "Cannot implement methods for built-in type '" + impl->typeName +
                                "'; its methods are provided by the language and cannot be "
                                "replaced. Hint: wrap it in your own shape and implement "
                                "methods on that shape instead, or implement a "
                                "contract defined in this module with "
                                "`implements " + impl->typeName +
                                " with YourContract { ... }`.", "CAT0109");
            }
            std::unordered_map<std::string, FunctionSignature> implMethodSignatures;
            // `Self` in an implements method signature names the
            // target type (substituted below); the target and
            // contract arguments above/below stay outside this
            // context, so `Self` there is rejected by name.
            const bool previousSelfTypeAllowed = selfTypeAllowed;
            selfTypeAllowed = true;
            for (const auto& method : impl->methods) {
                // `share fn` exports a method with its type
                // (PRD section 1), so it only has an effect on an
                // inherent block of a `share shape`/`share
                // choice` declared in this module. A contract
                // implementation exports
                // as one unit with its `share shape`/`share
                // contract`; marking one method `share` would be
                // a second way to say it, so it is rejected by
                // name, the same way `share implements` is.
                if (method->isShared && impl->contractName.has_value()) {
                    reportError(
                        method.get(),
                        "`share fn` cannot be used inside a contract "
                        "implementation: the implementation exports "
                        "as one unit with its `share shape` and "
                        "`share contract`, so `share` on one method "
                        "would have no effect. Hint: remove `share`; "
                        "share the shape and the contract instead.", "CAT0110");
                } else if (method->isShared &&
                           !analysisResult.localSharedTypeNames.contains(
                               impl->typeName)) {
                    reportError(
                        method.get(),
                        "`share fn` exports a method with its type, "
                        "but '" + impl->typeName +
                            "' is not a `share shape` or `share "
                            "choice` declared in this module, so "
                            "`share` would have no effect. Hint: "
                            "declare it `share` in its defining "
                            "module, or remove `share` from the "
                            "method.", "CAT0110");
                }
                FunctionSignature signature;
                signature.typeParams = implTypeParams;
                signature.bounds = implBounds;
                if (impl->contractName.has_value()) {
                    signature.contractName = *impl->contractName;
                    const auto contractIt =
                        analysisResult.contractsByName.find(*impl->contractName);
                    if (contractIt != analysisResult.contractsByName.end()) {
                        signature.contractIdentity =
                            contractIt->second.identity;
                    }
                }

                for (const auto& param : method->params) {
                    if (param.isSelf) {
                        std::string vk = param.type ? param.type->viewKind : "";
                        ResolvedType selfType = targetType;
                        if (!vk.empty()) {
                            selfType = asViewType(targetType, vk);
                        }
                        signature.receiverType = selfType;
                    } else {
                        ResolvedType paramType = resolveTypeNode(param.type.get(), implParamSet);
                        if (paramType.name == "Self") {
                            const std::string vk = paramType.viewKind;
                            paramType = vk.empty() ? targetType
                                                   : asViewType(targetType, vk);
                        }
                        signature.paramTypes.push_back(paramType);
                    }
                }

                signature.returnType = method->returnType
                    ? resolveTypeNode(method->returnType.get(), implParamSet)
                    : makePlainType("Unit");
                if (signature.returnType.name == "Self") {
                    const std::string vk = signature.returnType.viewKind;
                    signature.returnType = vk.empty()
                        ? targetType
                        : asViewType(targetType, vk);
                }
                if (isRefMutSpanType(signature.returnType) &&
                    impl->contractName.has_value()) {
                    // The implementation spelling is legal
                    // exactly when the contract method
                    // spells `-> ref mut Span[T]` too
                    // (2026-12-27, option A); then it
                    // normalizes to the plain Span and the
                    // body owes the derivation proof.
                    // Without the contract spelling the
                    // view kind stays, so signature
                    // matching and the CAT0114 rule reject
                    // it with the contract tutor instead
                    // of silently widening the form.
                    const auto contractIt =
                        analysisResult.contractsByName.find(
                            *impl->contractName);
                    if (contractIt !=
                            analysisResult.contractsByName.end()) {
                        const auto methodIt =
                            contractIt->second.methods.find(
                                method->name);
                        if (methodIt !=
                                contractIt->second.methods.end() &&
                            methodIt->second
                                .contractRefMutSpanReturn) {
                            signature.returnType = plainSpanType(
                                signature.returnType);
                            signature.contractRefMutSpanReturn =
                                true;
                            signature
                                .viewReturnProvenWritableSpan =
                                true;
                        }
                    }
                }
                populateFunctionScopeMetadata(signature);
                // Conservative may-set seed, as for free
                // functions above; the body fixpoint narrows it.
                deriveConservativeViewReturnSource(signature);

                std::string fullMethodName = impl->typeName + "." + method->name;
                signature.compat = method->compatMetadata();
                signature.identity = currentModuleName + "::" + fullMethodName;
                if (analysisResult.functionsByName.contains(fullMethodName)) {
                    // No overloading and no specialization: a second
                    // definition (generic or concrete) for the same
                    // method name is rejected instead of overwriting
                    // the first.
                    reportError(method.get(),
                                "Duplicate method '" + fullMethodName +
                                    "'. Hint: keep one definition of '" + method->name +
                                    "' for '" + impl->typeName +
                                    "'; methods cannot be overloaded, "
                                    "redefined, or specialized for one "
                                    "instantiation.", "CAT0105");
                    continue;
                }
                analysisResult.functionSignatures[method.get()] = signature;
                analysisResult.functionsByName[fullMethodName] = signature;
                implMethodSignatures[method->name] = signature;
            }
            compatSuppressedTypeName = previousCompatSuppressed;
            selfTypeAllowed = previousSelfTypeAllowed;

            if (impl->contractName.has_value() &&
                *impl->contractName != "Send" &&
                *impl->contractName != "Sync") {
                ContractImplInfo info;
                info.targetName = impl->typeName;
                info.targetIdentity =
                    typeCatalog.nominalIdentityFor(impl->typeName);
                info.targetArgs = targetArgs;
                info.typeParams = implTypeParams;
                info.contractName = *impl->contractName;
                const auto contractIt =
                    analysisResult.contractsByName.find(*impl->contractName);
                if (contractIt != analysisResult.contractsByName.end()) {
                    info.contractIdentity = contractIt->second.identity;
                }
                for (const auto& arg : impl->contractArgs) {
                    info.contractArgs.push_back(
                        resolveTypeNode(arg.get(), implParamSet));
                }
                info.identity = currentModuleName + "::impl::" +
                    (info.targetIdentity.empty() ? info.targetName
                                                 : info.targetIdentity);
                for (const auto& arg : info.targetArgs) {
                    info.identity += "[" + arg.describe() + "]";
                }
                info.identity += " with " +
                    (info.contractIdentity.empty() ? info.contractName
                                                   : info.contractIdentity);
                for (const auto& arg : info.contractArgs) {
                    info.identity += "[" + arg.describe() + "]";
                }
                info.bounds = implBounds;
                info.isDerived = false;
                info.span = impl->span;
                registerContractImpl(std::move(info), impl);
                validateContractImplementation(*impl, implMethodSignatures,
                                               targetType);
                analysisResult.shapeContracts[impl->typeName].push_back(*impl->contractName);
            }
        }
    }

    // Static Pool drop check runs only now, with every manual
    // implementation registered: a payload shape implementing
    // `Drop` needs drop however plain its fields, and that
    // fact is invisible before the implements blocks above.
    for (const auto& [stat, poolType] : pendingStaticPools) {
        std::vector<NominalExpansion> visiting;
        std::unordered_map<std::string, bool> dropMemo;
        int dropTaints = 0;
        if (!poolType.params.empty() &&
            typeNeedsDrop(poolType.params.front(), visiting, dropMemo,
                          dropTaints)) {
            reportError(
                stat,
                "Static '" + stat->name + "' type '" + poolType.describeDiagnostic() +
                    "' needs drop: payload '" +
                    poolType.params.front().describeDiagnostic() +
                    "' must be dropped exactly once, and a static is never "
                    "dropped. Hint: use a payload with no drop effect, for "
                    "example `Pool[Node, N]` with plain fields, or keep the "
                    "pool in a local `var` so its payloads drop at scope exit.", "CAT0111");
        }
    }

    // Field checks for `@derive` run last, with every manual
    // implementation registered.
    validateDeriveFields(module);
}

void SemanticAnalyzer::validateContractImplementation(
    const ImplementsDecl& impl,
    const std::unordered_map<std::string, FunctionSignature>& implMethods,
    const ResolvedType& targetType) {
    const std::string& contractName = *impl.contractName;

    const auto contractIt = analysisResult.contractsByName.find(contractName);
    if (contractIt == analysisResult.contractsByName.end()) {
        reportError(
            &impl,
            "Unknown contract '" + contractName +
                "' in implements declaration. Hint: declare `contract " +
                contractName +
                " { ... }` in this module, import a `share contract " +
                contractName +
                "` from its defining module, or use a builtin contract "
                "such as `Show` or `Default`.", "CAT0109");
        return;
    }
    if (impl.contractArgs.size() != contractIt->second.typeParams.size()) {
        reportError(
            &impl,
            "Contract '" + contractName + "' expects " +
                std::to_string(contractIt->second.typeParams.size()) +
                " type argument(s), got " +
                std::to_string(impl.contractArgs.size()) +
                ". Hint: write the contract with its type arguments, "
                "for example `implements " + impl.typeName + " with " +
                contractName + "[Int32] { ... }`.", "CAT0104");
        return;
    }
    // Implementing the same contract twice for one type is the
    // overlap check in registerContractImpl; it also covers the
    // generic-against-concrete pair that specialization would need.

    const ContractInfo& contract = contractIt->second;
    for (const auto& [methodName, contractSig] : contract.methods) {
        const auto implIt = implMethods.find(methodName);
        if (implIt == implMethods.end()) {
            reportError(&impl, "Contract '" + contractName + "' is not fully implemented: missing method '" + methodName + "'.", "CAT0109");
            continue;
        }

        const FunctionSignature& implSig = implIt->second;

        // `Self` in the contract resolves to the implementing type
        // (`Box[T]` for a generic block), and the contract's own
        // type parameters resolve to the written contract arguments.
        const auto substituteSelf = [&](const ResolvedType& t) {
            std::unordered_map<std::string, ResolvedType> bindings;
            bindings["Self"] = targetType;
            std::vector<std::string> implParams;
            for (const auto& arg : impl.targetArgs) {
                collectImplTypeParams(*arg, typeCatalog, *this, implParams);
            }
            const std::unordered_set<std::string> implParamSet(
                implParams.begin(), implParams.end());
            for (size_t i = 0; i < contract.typeParams.size() &&
                                i < impl.contractArgs.size();
                 ++i) {
                bindings[contract.typeParams[i]] =
                    resolveTypeNode(impl.contractArgs[i].get(), implParamSet);
            }
            ResolvedType out = substituteType(t, bindings);
            if (!t.viewKind.empty() && out.viewKind.empty()) {
                out = asViewType(out, t.viewKind);
            }
            return out;
        };

        if (contractSig.receiverType.has_value() != implSig.receiverType.has_value()) {
            reportError(&impl, "Method '" + methodName + "' receiver type does not match contract '" + contractName + "'.", "CAT0109");
        } else if (contractSig.receiverType.has_value()) {
            const ResolvedType expectedReceiver = substituteSelf(contractSig.receiverType.value());
            if (expectedReceiver.isView() != implSig.receiverType->isView() || 
                expectedReceiver.viewKind != implSig.receiverType->viewKind) {
                reportError(&impl, "Method '" + methodName + "' receiver type does not match contract '" + contractName + "': expected " + expectedReceiver.describeDiagnostic() + ", got " + implSig.receiverType->describeDiagnostic() + ".", "CAT0109");
            }
        }

        if (contractSig.paramTypes.size() != implSig.paramTypes.size()) {
            reportError(&impl, "Method '" + methodName + "' does not match contract '" + contractName +
                                 "': expected " + std::to_string(contractSig.paramTypes.size()) +
                                 (contractSig.paramTypes.size() == 1 ? " parameter, got " : " parameters, got ") +
                                 std::to_string(implSig.paramTypes.size()) + ".", "CAT0109");
            continue;
        }

        for (size_t i = 0; i < contractSig.paramTypes.size(); ++i) {
            const ResolvedType expected = substituteSelf(contractSig.paramTypes[i]);
            const ResolvedType actual = implSig.paramTypes[i];
            if (expected.describe() != actual.describe()) {
                reportError(&impl, "Method '" + methodName + "' parameter " + std::to_string(i) +
                                     " does not match contract '" + contractName + "': expected " +
                                     expected.describeDiagnostic() + ", got " + actual.describeDiagnostic() + ".", "CAT0109");
            }
        }

        const ResolvedType expectedReturn = substituteSelf(contractSig.returnType);
        if (expectedReturn.describe() != implSig.returnType.describe() ||
            contractSig.contractRefMutSpanReturn !=
                implSig.contractRefMutSpanReturn) {
            // The contract-only `ref mut Span[T]` spelling
            // (2026-12-27, option A) is part of the
            // signature even though both sides store the
            // plain Span: spell it back in the diagnostic
            // and tutor the exact fix for each direction.
            const auto spelled = [](bool refMutSpan,
                                    const ResolvedType& type) {
                return refMutSpan
                    ? "ref mut " + type.describeDiagnostic()
                    : type.describeDiagnostic();
            };
            std::string hint;
            if (contractSig.contractRefMutSpanReturn &&
                !implSig.contractRefMutSpanReturn) {
                hint = " Hint: contract '" + contractName +
                    "' promises a writable Span, so spell the "
                    "implementation return exactly as `-> " +
                    spelled(true, expectedReturn) +
                    "` and derive the Span on every return "
                    "path from a unique `ref mut` source; a "
                    "plain `Span` return does not carry that "
                    "proof.";
            } else if (!contractSig.contractRefMutSpanReturn &&
                       isRefMutSpanType(implSig.returnType)) {
                hint = " Hint: `-> ref mut Span[T]` is a "
                    "contract-only spelling: add it to the "
                    "method in contract '" + contractName +
                    "' as well (every implementation then "
                    "owes the `ref mut` derivation proof), "
                    "or return the plain `Span[T]` here.";
            }
            reportError(&impl, "Method '" + methodName + "' return type does not match contract '" +
                                 contractName + "': expected " +
                                 spelled(contractSig.contractRefMutSpanReturn,
                                         expectedReturn) +
                                 ", got " +
                                 spelled(implSig.contractRefMutSpanReturn,
                                         implSig.returnType) + "." + hint, "CAT0109");
        }
    }
}

void SemanticAnalyzer::validateNamedLayouts(const ModuleDecl* module) {
    for (const auto& decl : module->declarations) {
        if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                continue;
            }
            bool hadSpecificError = false;
            std::vector<NominalExpansion> stack{
                rootExpansion(typeCatalog, shape->name, shape->typeParams)};
            const auto* info = lookupShape(shape->name);
            if (info) {
                for (const auto& field : shape->fields) {
                    // Re-validate arena payloads now that every shape
                    // is registered (a field may name a shape declared
                    // later); identical diagnostics are deduplicated.
                    const auto fieldTypeIt = info->fields.find(field.name);
                    if (fieldTypeIt != info->fields.end()) {
                        validateArenaTypesInType(fieldTypeIt->second, shape);
                        // Same re-validation for Array[T, N] byte
                        // size: the element shape may only be
                        // registered now. A specific overflow
                        // diagnostic replaces the generic layout
                        // error below.
                        hadSpecificError =
                            validateArrayLayoutSizesInType(fieldTypeIt->second, field.span) ||
                            hadSpecificError;
                    }
                    const auto fieldIt = info->fields.find(field.name);
                    if (fieldIt == info->fields.end()) {
                        continue;
                    }
                    // An owned-field tuple shape field is
                    // exact: the shape drop glue drops the
                    // tuple whole, owned fields once
                    // (integrasi53 residual).
                    hadSpecificError = validateOwnedLayoutDependency(shape->name, fieldIt->second, field.span, stack) || hadSpecificError;
                }
            }

            ResolvedType type = makeOwnedType(shape->name);
            const auto layout = computeTypeLayout(type, analysisResult, target);
            if (!layout.has_value() && !hadSpecificError) {
                reportError(shape, "Type layout could not be resolved for '" + shape->name + "'. Use indirection or remove recursive owned fields.", "CAT0111");
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                continue;
            }
            bool hadSpecificError = false;
            std::vector<NominalExpansion> stack{
                rootExpansion(typeCatalog, choice->name, choice->typeParams)};
            const auto* info = lookupChoice(choice->name);
            if (info) {
                for (const auto& [variantName, variantInfo] : info->variants) {
                    for (const auto& payloadType : variantInfo.payloadTypes) {
                        validateArenaTypesInType(payloadType, choice);
                    }
                }
                for (const auto& variant : choice->variants) {
                    const auto variantIt = info->variants.find(variant.tag);
                    if (variantIt == info->variants.end()) {
                        continue;
                    }
                    for (size_t i = 0; i < variant.payloads.size() && i < variantIt->second.payloadTypes.size(); ++i) {
                        hadSpecificError = validateOwnedLayoutDependency(choice->name, variantIt->second.payloadTypes[i], variant.payloads[i].span, stack) || hadSpecificError;
                        hadSpecificError =
                            validateArrayLayoutSizesInType(
                                variantIt->second.payloadTypes[i], variant.payloads[i].span) ||
                            hadSpecificError;
                    }
                }
            }

            ResolvedType type = makeOwnedType(choice->name);
            const auto layout = computeTypeLayout(type, analysisResult, target);
            if (!layout.has_value() && !hadSpecificError) {
                reportError(choice, "Type layout could not be resolved for '" + choice->name + "'. Use indirection or remove recursive owned payloads.", "CAT0111");
            }
        }
    }

    // Function and method signatures were resolved before every
    // shape/choice field was registered, so an Array[Shape, N]
    // parameter spelled before Shape's declaration could not
    // stride-check at its spelling. Re-check every signature now
    // that the analysis is complete; the per-type dedupe keeps
    // this from repeating a diagnostic already reported.
    const auto validateSignature = [this](const FnDecl* fn) {
        const auto sigIt = analysisResult.functionSignatures.find(fn);
        if (sigIt == analysisResult.functionSignatures.end()) {
            return;
        }
        const FunctionSignature& signature = sigIt->second;
        const size_t paramOffset =
            fn->params.size() == signature.paramTypes.size() + 1 ? 1 : 0;
        for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
            const size_t declIndex = i + paramOffset;
            validateArrayLayoutSizesInType(
                signature.paramTypes[i],
                declIndex < fn->params.size() ? fn->params[declIndex].span : fn->span);
        }
        validateArrayLayoutSizesInType(
            signature.returnType,
            fn->returnType ? fn->returnType->span : fn->span);
    };
    for (const auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<FnDecl*>(decl.get())) {
            validateSignature(fn);
        } else if (auto* impl = dynamic_cast<ImplementsDecl*>(decl.get())) {
            for (const auto& method : impl->methods) {
                validateSignature(method.get());
            }
        } else if (auto* contract = dynamic_cast<ContractDecl*>(decl.get())) {
            for (const auto& method : contract->methods) {
                validateSignature(method.get());
            }
        }
    }
}

bool SemanticAnalyzer::validateOwnedLayoutDependency(
    const std::string& rootName,
    const ResolvedType& type,
    const SourceSpan& span,
    std::vector<NominalExpansion>& stack) {
    if (type.name == "Array" && type.params.size() == 2) {
        // Inline elements: the element type is part of this
        // value's layout, so a cycle through Array[T, N] has no
        // finite size (heap Vec/Arena are indirections, exempt
        // below). Checked before the plain-category return
        // because a plain-element Array is category Plain.
        return validateOwnedLayoutDependency(
            rootName, type.params.front(), span, stack);
    }
    if (type.isUnknown() || type.isOpaqueExternal() || type.isPlain() || type.isView() || type.isGeneric) {
        return false;
    }
    if (type.name == "Str" || type.name == "Span" ||
        isRawBorrowTypeName(type.name) ||
        type.name == "OwnedCStr" || type.name == "Vec" || type.name == "Map" || type.name == "Set" ||
        type.name == "Queue" || type.name == "Arena" || type.name == "Id" ||
        type.name == "ArenaError" || type.name == "CStrError" || type.name == "Anchor" ||
        type.name == "Addr" || type.name == "RawPtr" || type.name == "RawMut" ||
        type.name == "Fn") {
        return false;
    }

    // A revisit of the same nominal is a layout cycle only
    // when its type arguments do not shrink against the
    // nearest ancestor instantiation: `Wrap[Wrap[Int32]]`
    // expands to a `Wrap[Int32]` field and terminates,
    // while `Node[T] { next: Node[Vec[T]] }` expands to
    // `Node[Vec[Vec[T]]]` and never reaches a finite
    // layout, so it is named here instead of expanding
    // until the compiler runs out of stack or memory.
    const NominalExpansion entry = expansionOf(type);
    if (const NominalExpansion* ancestor =
            nearestAncestor(stack, entry.nominal);
        ancestor && entry.paramSize >= ancestor->paramSize) {
        std::string cycle;
        bool inCycle = false;
        for (const NominalExpansion& frame : stack) {
            if (&frame == ancestor) {
                inCycle = true;
            }
            if (!inCycle) {
                continue;
            }
            if (!cycle.empty()) {
                cycle += " -> ";
            }
            cycle += frame.display;
        }
        cycle += " -> " + entry.display;
        reportError(
            span,
            "Owned type layout cycle requires indirection: " + cycle +
                ". Hint: store the recursive value through an "
                "indirection such as `Vec[...]`, `Arena[...]`, "
                "`Anchor[...]`, or an `Id[...]` handle, or remove "
                "the recursive owned field.",
            "CAT0111");
        return true;
    }
    if (stack.size() >= 128) {
        reportError(
            span,
            "Owned type layout is nested too deeply at '" +
                entry.display +
                "'. Hint: split the nested type into named shapes "
                "with fewer inline layers, or store part of it "
                "through `Vec[...]` or `Arena[...]`.",
            "CAT0111");
        return true;
    }

    if (type.name == "Pool" && type.params.size() == 2) {
        // Inline slots: the payload is part of this value's layout,
        // so a cycle through Pool[T, N] has no finite size. (Heap
        // Arena[T] above is an indirection and stays exempt.)
        return validateOwnedLayoutDependency(
            rootName, type.params.front(), span, stack);
    }

    const auto* shape = lookupShapeForType(type);
    const auto* choice = lookupChoiceForType(type);
    if (!shape && !choice) {
        return false;
    }

    stack.push_back(entry);
    bool hadError = false;

    if (shape) {
        for (const auto& fieldName : shape->fieldOrder) {
            const auto fieldIt = shape->fields.find(fieldName);
            if (fieldIt == shape->fields.end()) {
                continue;
            }
            const ResolvedType fieldType = instantiateGenericType(
                fieldIt->second,
                shape->typeParams,
                type.params,
                "shape '" + type.name + "'");
            hadError = validateOwnedLayoutDependency(rootName, fieldType, span, stack) || hadError;
        }
    }

    if (choice) {
        for (const auto& variantName : choice->variantOrder) {
            const auto variantIt = choice->variants.find(variantName);
            if (variantIt == choice->variants.end()) {
                continue;
            }
            for (const auto& payloadType : variantIt->second.payloadTypes) {
                const ResolvedType instantiatedPayload = instantiateGenericType(
                    payloadType,
                    choice->typeParams,
                    type.params,
                    "choice '" + type.name + "'");
                hadError = validateOwnedLayoutDependency(rootName, instantiatedPayload, span, stack) || hadError;
            }
        }
    }

    stack.pop_back();
    return hadError;
}

} // namespace claw::frontend
