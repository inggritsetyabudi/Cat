#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace claw::frontend {

using namespace sema_detail;

std::shared_ptr<Symbol> SemanticAnalyzer::lookupSymbol(const std::string& name) const {
    return const_cast<ScopeTree&>(scopes).lookup(name);
}

const FunctionSignature* SemanticAnalyzer::findSignatureByIdentity(
    const std::string& identity) const {
    if (identity.empty()) {
        return nullptr;
    }
    for (const auto& [name, signature] :
         analysisResult.functionsByName) {
        (void)name;
        if (signature.identity == identity) {
            return &signature;
        }
    }
    for (const auto& [fn, signature] :
         analysisResult.functionSignatures) {
        (void)fn;
        if (signature.identity == identity) {
            return &signature;
        }
    }
    // Imported declarations that never registered under a
    // local name (a qualified module call's callee, an
    // implementation reachable only through its contract):
    // search the imported bindings recursively.
    const std::function<const FunctionSignature*(
        const ImportedBinding&, int)>
        searchBinding = [&](const ImportedBinding& binding,
                            int depth) -> const FunctionSignature* {
        if (depth > 8) {
            return nullptr;
        }
        if (binding.functionSignature.has_value() &&
            binding.functionSignature->identity == identity) {
            return &*binding.functionSignature;
        }
        for (const auto& [methodName, signature] :
             binding.exportedMethods) {
            (void)methodName;
            if (signature.identity == identity) {
                return &signature;
            }
        }
        for (const auto& exported : binding.exportedContractImpls) {
            for (const auto& [methodName, signature] :
                 exported.methods) {
                (void)methodName;
                if (signature.identity == identity) {
                    return &signature;
                }
            }
        }
        if (binding.moduleInfo) {
            for (const auto& [itemName, item] :
                 binding.moduleInfo->exportedItems) {
                (void)itemName;
                if (const auto* found =
                        searchBinding(item, depth + 1)) {
                    return found;
                }
            }
        }
        return nullptr;
    };
    for (const auto& binding : importedBindings) {
        if (const auto* found = searchBinding(binding, 0)) {
            return found;
        }
    }
    return nullptr;
}

std::optional<ViewSourceEvaluation>
SemanticAnalyzer::evaluateViewSourceEquation(
    const ViewSourceExpr& expr,
    const std::unordered_map<std::string, ResolvedType>& bindings,
    const std::vector<BoundInfo>& assumedBounds,
    const std::unordered_map<std::string, ViewReturnEquationInfo>&
        registry,
    bool* stable) const {
    // Least-fixpoint evaluation over instantiation states
    // (callee identity + type arguments + assumed bounds +
    // sibling registry). A recursive term contributes the
    // state's current value, starting empty, so only
    // parameters some base return reaches enter the set --
    // the same least fixpoint the collapsed summaries use,
    // now per instantiation. Sets only grow (poison, an
    // unproven selected input, is the top element), each
    // bounded by the callee's parameter count, so iteration
    // terminates; the caps are backstops that fall back to
    // the complete conservative set, never to a guess.
    struct EvalState {
        ViewSourceExpr expr;
        std::unordered_map<std::string, ResolvedType> bindings;
        std::vector<BoundInfo> bounds;
        std::unordered_map<std::string, ViewReturnEquationInfo>
            registry;
        std::optional<ViewSourceEvaluation> value =
            ViewSourceEvaluation{};
    };
    std::unordered_map<std::string, EvalState> states;
    std::unordered_set<std::string> visiting;
    bool dirty = false;

    const auto stripView = [](ResolvedType type) {
        type.viewKind.clear();
        type.viewScope.clear();
        if (type.category == TypeCategory::View) {
            type.category = TypeCategory::Owned;
        }
        return type;
    };
    const std::function<bool(
        const ResolvedType&, const ResolvedType&,
        std::unordered_map<std::string, ResolvedType>&)>
        matchPattern = [&](const ResolvedType& pattern,
                           const ResolvedType& actual,
                           std::unordered_map<std::string,
                                              ResolvedType>& bound)
        -> bool {
        if (pattern.isGeneric) {
            const auto it = bound.find(pattern.name);
            if (it == bound.end()) {
                bound[pattern.name] = stripView(actual);
                return true;
            }
            return sameType(it->second, stripView(actual));
        }
        const ResolvedType patternBase = stripView(pattern);
        const ResolvedType actualBase = stripView(actual);
        if (!patternBase.nominalIdentity.empty() &&
            !actualBase.nominalIdentity.empty()) {
            if (patternBase.nominalIdentity !=
                actualBase.nominalIdentity) {
                return false;
            }
        } else if (canonicalTypeName(patternBase.name) !=
                   canonicalTypeName(actualBase.name)) {
            return false;
        }
        if (patternBase.params.size() !=
            actualBase.params.size()) {
            return false;
        }
        for (size_t i = 0; i < patternBase.params.size(); ++i) {
            if (!matchPattern(patternBase.params[i],
                              actualBase.params[i], bound)) {
                return false;
            }
        }
        return true;
    };
    const auto sameContract = [](const std::string& leftName,
                                 const std::string& leftIdentity,
                                 const std::string& rightName,
                                 const std::string& rightIdentity) {
        if (!leftIdentity.empty() && !rightIdentity.empty()) {
            return leftIdentity == rightIdentity;
        }
        return leftName == rightName;
    };
    const std::function<std::string(const ResolvedType&)> typeKey =
        [&](const ResolvedType& type) {
            std::string key = type.describeQualified();
            key += type.isGeneric ? "<generic>" : "<concrete>";
            key += "|" + type.nominalIdentity + "|" +
                   type.viewKind + "|" + type.scopeName + "|" +
                   type.viewScope + "[";
            for (const auto& param : type.params) {
                key += typeKey(param) + ",";
            }
            key += "]";
            return key;
        };
    const auto boundsKey =
        [&](const std::vector<BoundInfo>& bounds) {
            std::vector<std::string> parts;
            for (const auto& bound : bounds) {
                std::string part = bound.param + ":" +
                    (bound.contractIdentity.empty()
                         ? bound.contract
                         : bound.contractIdentity) +
                    "[";
                for (const auto& arg : bound.contractArgs) {
                    part += typeKey(arg) + ",";
                }
                part += "]";
                parts.push_back(std::move(part));
            }
            std::sort(parts.begin(), parts.end());
            std::string key;
            for (const auto& part : parts) {
                key += part + ";";
            }
            return key;
        };
    const auto mergeBounds =
        [&](std::vector<BoundInfo> left,
            const std::vector<BoundInfo>& right) {
            for (const auto& bound : right) {
                const bool present = std::any_of(
                    left.begin(), left.end(),
                    [&](const BoundInfo& existing) {
                        return existing.param == bound.param &&
                            sameContract(existing.contract,
                                         existing.contractIdentity,
                                         bound.contract,
                                         bound.contractIdentity) &&
                            existing.contractArgs.size() ==
                                bound.contractArgs.size() &&
                            std::equal(
                                existing.contractArgs.begin(),
                                existing.contractArgs.end(),
                                bound.contractArgs.begin(),
                                [](const ResolvedType& a,
                                   const ResolvedType& b) {
                                    return sameType(a, b);
                                });
                    });
                if (!present) {
                    left.push_back(bound);
                }
            }
            return left;
        };
    const auto substituteBounds =
        [&](const std::vector<BoundInfo>& bounds,
            const std::unordered_map<std::string, ResolvedType>&
                bound) {
            std::vector<BoundInfo> substituted;
            for (BoundInfo info : bounds) {
                // A bound on a callee parameter becomes a
                // fact about the type it was instantiated
                // with: rename it when that type is itself a
                // generic parameter, drop it when concrete
                // (the implementation registry proves it).
                // Keeping the callee's parameter name would
                // let it masquerade as a bound on a
                // same-spelled parameter of the caller.
                const auto actual = bound.find(info.param);
                if (actual != bound.end()) {
                    if (!actual->second.isGeneric) {
                        continue;
                    }
                    info.param = actual->second.name;
                }
                for (auto& arg : info.contractArgs) {
                    arg = substituteType(arg, bound);
                }
                substituted.push_back(std::move(info));
            }
            return substituted;
        };

    using Registry =
        std::unordered_map<std::string, ViewReturnEquationInfo>;
    using Bindings =
        std::unordered_map<std::string, ResolvedType>;

    const std::function<std::optional<ViewSourceEvaluation>(
        const ViewSourceExpr&, const Bindings&,
        const std::vector<BoundInfo>&, const Registry&)>
        evaluateExpr =
            [&](const ViewSourceExpr& current,
                const Bindings& bound,
                const std::vector<BoundInfo>& bounds,
                const Registry& reg)
        -> std::optional<ViewSourceEvaluation> {
        if (current.unknown) {
            return std::nullopt;
        }
        ViewSourceEvaluation evaluation;
        evaluation.sources = current.params;
        evaluation.paramPaths = current.paramPaths;
        evaluation.staticClaims = current.staticClaims;
        for (const auto& term : current.calls) {
            // Selected callee parameter indices, resolved
            // below; the term's conservative set is the
            // fallback whenever resolution cannot prove a
            // narrower subset.
            std::optional<std::set<size_t>> selected;
            // Path confinement per selected callee parameter,
            // from the resolved callee's own evaluation; a
            // fallback/summary selection leaves it empty
            // (whole root).
            ViewSourcePaths selectedPaths;
            // Static Pool claims the resolved callee's own
            // return carries: they travel with the result
            // whether or not any parameter is selected.
            std::set<std::string> termClaims;
            bool poison = false;
            const auto fallback = [&]() {
                if (term.hasFixedSources) {
                    selected = std::set<size_t>(
                        term.fixedSources.begin(),
                        term.fixedSources.end());
                }
            };

            // Evaluate one resolved callee (declaration
            // signature and/or registry equation) at the
            // given type arguments as a fixpoint state.
            const auto evaluateCallee =
                [&](const std::string& identity,
                    const FunctionSignature* signature,
                    const ViewReturnEquationInfo* info,
                    std::vector<ResolvedType> typeArgs) {
                    const std::optional<ViewSourceExpr> equation =
                        signature && signature->viewReturnSourceExpr
                            ? signature->viewReturnSourceExpr
                            : info
                                ? std::optional<ViewSourceExpr>(
                                      info->sources)
                                : std::nullopt;
                    if (!equation.has_value()) {
                        if (signature) {
                            termClaims =
                                signature->viewReturnStaticClaims;
                        }
                        if (signature &&
                            (signature->viewReturnSourceProven ||
                             signature
                                 ->hasViewReturnSourceSummary())) {
                            selected =
                                signature->viewReturnSources();
                        } else if (info) {
                            selected = std::set<size_t>(
                                info->fallbackSources.begin(),
                                info->fallbackSources.end());
                        } else {
                            fallback();
                        }
                        return;
                    }
                    const std::vector<std::string> typeParams =
                        signature ? signature->typeParams
                                  : info->typeParams;
                    while (typeArgs.size() < typeParams.size()) {
                        ResolvedType placeholder;
                        placeholder.name =
                            typeParams[typeArgs.size()];
                        placeholder.category =
                            TypeCategory::Owned;
                        placeholder.isGeneric = true;
                        typeArgs.push_back(placeholder);
                    }
                    Bindings calleeBindings = buildTypeBindings(
                        typeParams, typeArgs);
                    std::vector<BoundInfo> calleeBounds = bounds;
                    calleeBounds = mergeBounds(
                        std::move(calleeBounds),
                        substituteBounds(
                            signature ? signature->bounds
                                      : info->bounds,
                            calleeBindings));
                    Registry calleeRegistry = reg;
                    if (signature) {
                        for (const auto& [key, entry] :
                             signature
                                 ->viewReturnCalleeEquations) {
                            calleeRegistry.emplace(key, entry);
                        }
                    }
                    std::string key = identity + "<";
                    for (const auto& arg : typeArgs) {
                        key += typeKey(arg) + ",";
                    }
                    key += ">|" + boundsKey(calleeBounds) + "|";
                    std::vector<std::string> registryKeys;
                    for (const auto& [regKey, entry] :
                         calleeRegistry) {
                        (void)entry;
                        registryKeys.push_back(regKey);
                    }
                    std::sort(registryKeys.begin(),
                              registryKeys.end());
                    for (const auto& regKey : registryKeys) {
                        key += regKey + ";";
                    }
                    if (!states.contains(key)) {
                        if (states.size() >= 512) {
                            // Growing instantiations
                            // (`walk[Box[T]]` recursing on
                            // `Box[Box[T]]`): the complete
                            // conservative set stays sound.
                            fallback();
                            if (signature) {
                                termClaims = signature
                                    ->viewReturnStaticClaims;
                            }
                            if (!selected.has_value() &&
                                signature &&
                                signature
                                    ->hasViewReturnSourceSummary()) {
                                selected = signature
                                               ->viewReturnSources();
                            }
                            return;
                        }
                        EvalState state;
                        state.expr = *equation;
                        state.bindings = calleeBindings;
                        state.bounds = calleeBounds;
                        state.registry = calleeRegistry;
                        states.emplace(key, std::move(state));
                        dirty = true;
                    }
                    if (visiting.contains(key)) {
                        const auto& stateValue = states[key].value;
                        selected = stateValue.has_value()
                            ? std::optional<std::set<size_t>>(
                                  stateValue->sources)
                            : std::nullopt;
                        if (stateValue.has_value()) {
                            termClaims = stateValue->staticClaims;
                            selectedPaths = stateValue->paramPaths;
                        }
                        poison = !selected.has_value();
                        return;
                    }
                    const EvalState snapshot = states[key];
                    visiting.insert(key);
                    std::optional<ViewSourceEvaluation> value =
                        evaluateExpr(snapshot.expr,
                                     snapshot.bindings,
                                     snapshot.bounds,
                                     snapshot.registry);
                    visiting.erase(key);
                    if (states[key].value != value) {
                        states[key].value = value;
                        dirty = true;
                    }
                    selected = value.has_value()
                        ? std::optional<std::set<size_t>>(
                              value->sources)
                        : std::nullopt;
                    if (value.has_value()) {
                        termClaims = value->staticClaims;
                        selectedPaths = value->paramPaths;
                    }
                    poison = !selected.has_value();
                };

            if (term.isContractDispatch &&
                term.receiverType.has_value()) {
                const ResolvedType receiver = stripView(
                    substituteType(*term.receiverType, bound));
                std::vector<ResolvedType> contractArgs;
                for (const auto& arg : term.contractArgs) {
                    contractArgs.push_back(
                        substituteType(arg, bound));
                }
                // Resolve the one implementation the overlap
                // rule admits for this receiver and contract.
                // A generic receiver, an invisible
                // implementation, an unprovable impl bound, or
                // any ambiguity keeps the conservative set:
                // narrowing is claimed only from the resolved
                // implementation's own equation.
                const FunctionSignature* resolved = nullptr;
                std::vector<ResolvedType> resolvedTypeArgs;
                if (!receiver.isGeneric &&
                    !receiver.isUnknown() &&
                    !receiver.isOpaqueExternal()) {
                    size_t implMatches = 0;
                    Bindings implBindings;
                    for (const auto& impl :
                         analysisResult.contractImpls) {
                        if (impl.isDerived ||
                            !sameContract(
                                impl.contractName,
                                impl.contractIdentity,
                                term.contractName,
                                term.contractIdentity) ||
                            impl.targetArgs.size() !=
                                receiver.params.size() ||
                            impl.contractArgs.size() !=
                                contractArgs.size()) {
                            continue;
                        }
                        if (!impl.targetIdentity.empty() &&
                            !receiver.nominalIdentity.empty()) {
                            if (impl.targetIdentity !=
                                receiver.nominalIdentity) {
                                continue;
                            }
                        } else if (canonicalTypeName(
                                       impl.targetName) !=
                                   canonicalTypeName(
                                       receiver.name)) {
                            continue;
                        }
                        Bindings candidate;
                        bool matched = true;
                        for (size_t i = 0;
                             i < impl.targetArgs.size(); ++i) {
                            matched = matched &&
                                matchPattern(impl.targetArgs[i],
                                             receiver.params[i],
                                             candidate);
                        }
                        for (size_t i = 0;
                             i < impl.contractArgs.size(); ++i) {
                            matched = matched &&
                                matchPattern(impl.contractArgs[i],
                                             contractArgs[i],
                                             candidate);
                        }
                        if (!matched) {
                            continue;
                        }
                        bool boundsOk = true;
                        for (const auto& implBound : impl.bounds) {
                            const auto actual =
                                candidate.find(implBound.param);
                            if (actual == candidate.end()) {
                                boundsOk = false;
                                break;
                            }
                            std::vector<ResolvedType> boundArgs;
                            for (const auto& arg :
                                 implBound.contractArgs) {
                                boundArgs.push_back(
                                    substituteType(arg, candidate));
                            }
                            boundsOk = boundsOk &&
                                satisfiesContract(
                                    actual->second,
                                    implBound.contract, boundArgs,
                                    bounds,
                                    implBound.contractIdentity);
                        }
                        if (!boundsOk) {
                            continue;
                        }
                        ++implMatches;
                        implBindings = candidate;
                    }
                    if (implMatches == 1) {
                        const std::string suffix =
                            "." + term.methodName;
                        std::unordered_map<
                            std::string,
                            std::pair<const FunctionSignature*,
                                      Bindings>>
                            methodMatches;
                        for (const auto& [key, signature] :
                             analysisResult.functionsByName) {
                            if (signature.identity.empty() ||
                                key.size() <= suffix.size() ||
                                key.compare(
                                    key.size() - suffix.size(),
                                    suffix.size(), suffix) != 0 ||
                                !signature.receiverType
                                     .has_value() ||
                                !sameContract(
                                    signature.contractName,
                                    signature.contractIdentity,
                                    term.contractName,
                                    term.contractIdentity)) {
                                continue;
                            }
                            Bindings candidate = implBindings;
                            if (!matchPattern(
                                    *signature.receiverType,
                                    receiver, candidate)) {
                                continue;
                            }
                            methodMatches.emplace(
                                signature.identity,
                                std::make_pair(&signature,
                                               candidate));
                        }
                        if (methodMatches.size() == 1) {
                            const auto& [signature, candidate] =
                                methodMatches.begin()->second;
                            resolved = signature;
                            for (const auto& param :
                                 signature->typeParams) {
                                const auto it =
                                    candidate.find(param);
                                if (it != candidate.end()) {
                                    resolvedTypeArgs.push_back(
                                        it->second);
                                } else {
                                    ResolvedType placeholder;
                                    placeholder.name = param;
                                    placeholder.category =
                                        TypeCategory::Owned;
                                    placeholder.isGeneric = true;
                                    resolvedTypeArgs.push_back(
                                        placeholder);
                                }
                            }
                        }
                    }
                }
                if (resolved) {
                    evaluateCallee(resolved->identity, resolved,
                                   nullptr, resolvedTypeArgs);
                } else {
                    fallback();
                }
            } else if (!term.calleeIdentity.empty()) {
                std::vector<ResolvedType> typeArgs;
                for (const auto& arg : term.calleeTypeArgs) {
                    typeArgs.push_back(substituteType(arg, bound));
                }
                const FunctionSignature* signature =
                    findSignatureByIdentity(term.calleeIdentity);
                const auto infoIt = reg.find(term.calleeIdentity);
                const ViewReturnEquationInfo* info =
                    infoIt != reg.end() ? &infoIt->second : nullptr;
                if (info &&
                    (!signature ||
                     !signature->viewReturnSourceExpr
                          .has_value())) {
                    evaluateCallee(term.calleeIdentity, nullptr,
                                   info, typeArgs);
                } else if (signature) {
                    evaluateCallee(term.calleeIdentity, signature,
                                   nullptr, typeArgs);
                } else {
                    fallback();
                }
            } else {
                fallback();
            }

            if (poison || !selected.has_value()) {
                return std::nullopt;
            }
            evaluation.staticClaims.insert(termClaims.begin(),
                                           termClaims.end());
            for (const size_t index : *selected) {
                if (index >= term.inputs.size()) {
                    return std::nullopt;
                }
                const auto input = evaluateExpr(
                    term.inputs[index], bound, bounds, reg);
                if (!input.has_value()) {
                    return std::nullopt;
                }
                // Compose path confinement: the callee
                // borrows path `p` of its parameter, the
                // argument borrows path `q` of an enclosing
                // parameter, so the result borrows `q + p`.
                // A callee with no proven path (a builtin
                // receiver source, a conservative summary)
                // borrows somewhere inside the argument
                // value itself, so the result stays confined
                // to `q` (`self.values.span()` borrows
                // `values` of `self`). An argument with no
                // confinement may point anywhere in the
                // enclosing parameter, so it widens that
                // parameter back to its whole root.
                const auto calleePaths =
                    selectedPaths.find(index);
                const std::set<std::vector<std::string>>
                    wholeInput{{}};
                const std::set<std::vector<std::string>>&
                    suffixes =
                        calleePaths != selectedPaths.end()
                            ? calleePaths->second
                            : wholeInput;
                for (const size_t param : input->sources) {
                    const auto inputPaths =
                        input->paramPaths.find(param);
                    std::optional<
                        std::set<std::vector<std::string>>>
                        composed;
                    if (inputPaths != input->paramPaths.end()) {
                        composed =
                            std::set<std::vector<std::string>>{};
                        for (const auto& prefix :
                             inputPaths->second) {
                            for (const auto& suffix : suffixes) {
                                std::vector<std::string> path =
                                    prefix;
                                path.insert(path.end(),
                                            suffix.begin(),
                                            suffix.end());
                                composed->insert(std::move(path));
                            }
                        }
                    }
                    if (!evaluation.sources.contains(param)) {
                        evaluation.sources.insert(param);
                        if (composed.has_value()) {
                            evaluation.paramPaths[param] =
                                *composed;
                        }
                    } else if (!composed.has_value()) {
                        evaluation.paramPaths.erase(param);
                    } else if (const auto existing =
                                   evaluation.paramPaths.find(param);
                               existing !=
                               evaluation.paramPaths.end()) {
                        existing->second.insert(composed->begin(),
                                                composed->end());
                    }
                }
                evaluation.staticClaims.insert(
                    input->staticClaims.begin(),
                    input->staticClaims.end());
            }
        }
        return evaluation;
    };

    std::optional<ViewSourceEvaluation> result;
    int pass = 0;
    do {
        dirty = false;
        visiting.clear();
        result = evaluateExpr(expr, bindings, assumedBounds,
                              registry);
        ++pass;
    } while (dirty && pass < 256);
    if (stable) {
        *stable = !dirty;
    }
    return result;
}

std::optional<ViewSourceExpr> SemanticAnalyzer::resolveViewSources(
    const Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }

    if (dynamic_cast<const StringExpr*>(expr)) {
        return ViewSourceExpr{}; // static text borrows no owner
    }

    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        // `None` carries no borrow payload: like a string
        // literal it borrows no owner, so a function returning
        // `None` on one path and `Some(view)` on another has
        // exactly the view's sources.
        if (ident->name == "None") {
            const auto ctor = analysisResult.choiceConstructors.find(expr);
            if (ctor != analysisResult.choiceConstructors.end() &&
                typeMayCarryBorrow(ctor->second.resultType)) {
                return ViewSourceExpr{};
            }
        }
        const auto sym = lookupSymbol(ident->name);
        if (sym && sym->kind == SymbolKind::Variable) {
            if (sym->isStatic) {
                // A static Pool is not a static borrow like
                // static text: naming it in a view claims
                // the one exclusive root, so the equation
                // names that root and callers guard it. A
                // scalar/text static is shared and immutable,
                // so it borrows no owner.
                ViewSourceExpr sources;
                if (canonicalTypeName(sym->type.name) == "Pool") {
                    sources.staticClaims.insert(
                        nominalTypeIdentity(
                            currentModuleName == "<unknown>"
                                ? std::string{}
                                : currentModuleName,
                            ident->name));
                }
                return sources;
            }
            std::optional<ViewSourceExpr> sources =
                sym->viewSources;
            const auto joinStored =
                [&](const ViewSourceExpr& stored) {
                    if (sources.has_value()) {
                        sources = unionViewSources(
                            std::move(*sources), stored);
                    } else {
                        sources = stored;
                    }
                };
            if (!sym->backendBindingKey.empty()) {
                if (const auto local =
                        currentLocalStoreSources.find(
                            sym->backendBindingKey);
                    local != currentLocalStoreSources.end()) {
                    joinStored(local->second);
                }
            }
            if (sym->origin == BindingOrigin::Parameter &&
                sym->viewSources.has_value() &&
                sym->viewSources->params.size() == 1) {
                const size_t place =
                    *sym->viewSources->params.begin();
                if (const auto effect =
                        currentStoreEffectEquations.find(place);
                    effect !=
                        currentStoreEffectEquations.end()) {
                    joinStored(effect->second.sources);
                }
            }
            return sources;
        }
        return std::nullopt;
    }

    // A field/index projection of a place rooted at a
    // parameter confines the borrow to that path:
    // `self.values.span()` borrows `values` of `self`, not
    // the whole receiver, so a disjoint field may mutate
    // while the carrier lives. A projection of a carrier or
    // view-shape value is not a place field (its stored
    // borrow may point anywhere in the owner), so it keeps
    // the whole-root spelling.
    const auto projectSources =
        [&](const Expr* object,
            const std::string& step) -> std::optional<ViewSourceExpr> {
        auto sources = resolveViewSources(object);
        if (!sources.has_value() || sources->unknown ||
            sources->params.empty()) {
            return sources;
        }
        const Expr* root = object;
        while (root) {
            if (const auto* innerMember =
                    dynamic_cast<const MemberExpr*>(root)) {
                root = innerMember->object.get();
            } else if (const auto* innerIndex =
                           dynamic_cast<const IndexExpr*>(root)) {
                root = innerIndex->object.get();
            } else if (const auto* innerBorrow =
                           dynamic_cast<const BorrowExpr*>(root)) {
                root = innerBorrow->target.get();
            } else {
                break;
            }
        }
        const auto* ident = dynamic_cast<const IdentExpr*>(root);
        const auto symbol = ident ? lookupSymbol(ident->name)
                                  : std::shared_ptr<Symbol>{};
        if (!symbol || symbol->kind != SymbolKind::Variable ||
            !symbol->type.scopeName.empty() ||
            !symbol->type.viewScope.empty() ||
            symbol->type.name == "Str" ||
            symbol->type.name == "Span" ||
            symbol->type.name == "Maybe" ||
            symbol->type.name == "Result" ||
            symbol->type.name == "Fn") {
            return sources;
        }
        for (const size_t param : sources->params) {
            const auto existing = sources->paramPaths.find(param);
            std::set<std::vector<std::string>> projected;
            if (existing == sources->paramPaths.end()) {
                projected.insert({step});
            } else {
                for (std::vector<std::string> path :
                     existing->second) {
                    path.push_back(step);
                    projected.insert(std::move(path));
                }
            }
            sources->paramPaths[param] = std::move(projected);
        }
        return sources;
    };

    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return projectSources(member->object.get(), member->member);
    }

    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return projectSources(index->object.get(), "[]");
    }

    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return resolveViewSources(borrow->target.get());
    }

    // A view-shape literal carries the union of its fields'
    // sources: `PairView { first: a, second: b }` may borrow
    // both owners, and the return may-set must name both so
    // callers guard each one (scoped workspace regression).
    if (auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        ViewSourceExpr joined;
        for (const auto& field : shape->fields) {
            const ResolvedType* fieldType =
                lookupExprType(field.value.get());
            if (fieldType &&
                !typeMayCarryFnProvenance(*fieldType)) {
                continue; // owned/plain field borrows no owner
            }
            const auto source = resolveViewSources(field.value.get());
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        ViewSourceExpr joined;
        for (const auto& element : tuple->elements) {
            const ResolvedType* elementType =
                lookupExprType(element.get());
            if (elementType &&
                !typeMayCarryFnProvenance(*elementType)) {
                continue;
            }
            const auto source = resolveViewSources(element.get());
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }
    if (auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        // Collection literal (`vec[...]`, `set[...]`,
        // `map{k: v}` flattened pairs): the container
        // carries the union of its fn/carrier elements.
        ViewSourceExpr joined;
        for (const auto& element : array->elements) {
            const ResolvedType* elementType =
                lookupExprType(element.get());
            if (elementType &&
                !typeMayCarryFnProvenance(*elementType)) {
                continue;
            }
            const auto source = resolveViewSources(element.get());
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }
    if (auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
        // Implicit fn provenance: a `move` closure carries
        // exactly the provenance of its carrier/fn captures
        // (owned/plain captures are owned by the heap
        // environment and borrow no outside owner). A
        // borrow closure's environment is a stack slot, so
        // it can never cross a frame: an owned/plain borrow
        // capture makes the value unproven here, and the
        // borrow-store/return rules reject the rest by
        // name. No allocation or copy is introduced.
        ViewSourceExpr joined;
        for (const ClosureCapture& capture : closure->captures) {
            const auto symbol = lookupSymbol(capture.name);
            if (!symbol ||
                symbol->kind != SymbolKind::Variable) {
                return std::nullopt;
            }
            const bool carrierCapture =
                typeMayCarryFnProvenance(symbol->type) ||
                (symbol->viewSources.has_value() &&
                 (!symbol->viewSources->staticClaims.empty() ||
                  !symbol->viewSources->params.empty() ||
                  !symbol->viewSources->calls.empty()));
            if (!carrierCapture) {
                if (!closure->isMove) {
                    return std::nullopt;
                }
                continue;
            }
            if (!symbol->viewSources.has_value()) {
                return std::nullopt;
            }
            joined = unionViewSources(
                std::move(joined), *symbol->viewSources);
            if (!symbol->backendBindingKey.empty()) {
                if (const auto local =
                        currentLocalStoreSources.find(
                            symbol->backendBindingKey);
                    local != currentLocalStoreSources.end()) {
                    joined = unionViewSources(
                        std::move(joined), local->second);
                }
            }
        }
        if (joined.unknown) {
            return std::nullopt;
        }
        return joined;
    }

    const auto branchTail = [](const BlockStmt* block) -> const Expr* {
        if (!block || block->statements.empty()) return nullptr;
        const auto* stmt =
            dynamic_cast<const ExprStmt*>(block->statements.back().get());
        return stmt ? stmt->expr.get() : nullptr;
    };

    // Referent type of a receiver/operand expression, with
    // the borrow view stripped: the dispatch receiver
    // pattern (`T`, `Box[T]`, `Holder`) an equation term
    // carries for per-instantiation resolution.
    const auto referentType =
        [this](const Expr* target) -> std::optional<ResolvedType> {
        const ResolvedType* type = lookupExprType(target);
        if (!type) {
            return std::nullopt;
        }
        ResolvedType referent = *type;
        referent.viewKind.clear();
        referent.viewScope.clear();
        if (referent.category == TypeCategory::View) {
            referent.category = TypeCategory::Owned;
        }
        return referent;
    };
    // Type arguments of a generic implementation method at
    // this receiver: match the declaration's receiver
    // pattern (`Box[T]`) against the receiver's actual type
    // (`Box[Holder]`). Empty when any parameter stays
    // unbound; evaluation then keeps the conservative set.
    const auto deriveMethodTypeArgs =
        [this](const FunctionSignature& signature,
               const Expr* receiver) {
        std::vector<ResolvedType> typeArgs;
        if (signature.typeParams.empty() || !receiver) {
            return typeArgs;
        }
        const FunctionSignature* declaration =
            findSignatureByIdentity(signature.identity);
        const std::optional<ResolvedType> pattern =
            declaration && declaration->receiverType.has_value()
                ? declaration->receiverType
                : signature.receiverType;
        const ResolvedType* actual = lookupExprType(receiver);
        if (!pattern.has_value() || !actual) {
            return typeArgs;
        }
        std::unordered_map<std::string, ResolvedType> bound;
        const std::function<bool(const ResolvedType&,
                                 const ResolvedType&)>
            match = [&](const ResolvedType& pat,
                        const ResolvedType& act) -> bool {
            if (pat.isGeneric) {
                bound.emplace(pat.name, act);
                return true;
            }
            if (pat.params.size() != act.params.size()) {
                return false;
            }
            bool matched = true;
            for (size_t i = 0; i < pat.params.size(); ++i) {
                matched =
                    matched && match(pat.params[i], act.params[i]);
            }
            return matched;
        };
        ResolvedType actualBase = *actual;
        actualBase.viewKind.clear();
        actualBase.viewScope.clear();
        if (!match(*pattern, actualBase)) {
            return typeArgs;
        }
        for (const auto& param : signature.typeParams) {
            const auto it = bound.find(param);
            if (it == bound.end()) {
                return std::vector<ResolvedType>{};
            }
            ResolvedType arg = it->second;
            arg.viewKind.clear();
            arg.viewScope.clear();
            typeArgs.push_back(std::move(arg));
        }
        return typeArgs;
    };
    // Contract arguments of the bound that provided a
    // dispatch method, mirroring contractMethodSignature's
    // first-matching-bound choice so the equation term
    // names the same contract instantiation the body was
    // checked against.
    const auto boundContractArgs =
        [this](const ResolvedType& receiver,
               const std::string& contractName,
               const std::string& contractIdentity,
               const std::string& methodName) {
        std::vector<ResolvedType> args;
        if (!receiver.isGeneric) {
            return args;
        }
        for (const auto& bound : currentBounds) {
            if (bound.param != receiver.name) {
                continue;
            }
            const bool sameContract =
                !bound.contractIdentity.empty() &&
                        !contractIdentity.empty()
                    ? bound.contractIdentity == contractIdentity
                    : bound.contract == contractName;
            if (!sameContract) {
                continue;
            }
            const auto contractIt =
                analysisResult.contractsByName.find(bound.contract);
            if (contractIt == analysisResult.contractsByName.end() ||
                !contractIt->second.methods.contains(methodName)) {
                continue;
            }
            return bound.contractArgs;
        }
        return args;
    };

    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        const auto a = resolveViewSources(branchTail(ifExpr->thenBlock.get()));
        const auto b = resolveViewSources(branchTail(ifExpr->elseBlock.get()));
        if (!a.has_value() || !b.has_value()) return std::nullopt;
        return unionViewSources(*a, *b);
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        if (pickExpr->branches.empty()) return std::nullopt;
        ViewSourceExpr joined;
        for (const auto& branch : pickExpr->branches) {
            const auto source =
                resolveViewSources(branchTail(branch.body.get()));
            if (!source.has_value()) return std::nullopt;
            joined = unionViewSources(std::move(joined), *source);
        }
        return joined;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // `pool.take()` on a static Pool claims the exclusive
        // root: the equation names it, so a downgraded
        // `return ref handle` still guards the root at the
        // caller instead of looking like a static return.
        if (auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get());
            member && member->member == "take") {
            if (auto* objectIdent = dynamic_cast<const IdentExpr*>(
                    member->object.get())) {
                const auto sym = lookupSymbol(objectIdent->name);
                if (sym && sym->kind == SymbolKind::Variable &&
                    sym->isStatic &&
                    canonicalTypeName(sym->type.name) == "Pool") {
                    ViewSourceExpr sources;
                    sources.staticClaims.insert(
                        nominalTypeIdentity(
                            currentModuleName == "<unknown>"
                                ? std::string{}
                                : currentModuleName,
                            objectIdent->name));
                    return sources;
                }
            }
        }
        // Carrier constructors pass the payload's sources
        // through: `Some(self.values.span())` borrows exactly
        // what the span borrows, and `Fail(...)` carries only
        // the owned error, so it borrows no owner. Only the
        // builtin Maybe/Result carriers unwrap; a user choice
        // may not store a borrowed payload at all.
        const auto ctor = analysisResult.choiceConstructors.find(expr);
        if (ctor != analysisResult.choiceConstructors.end() &&
            typeMayCarryFnProvenance(ctor->second.resultType)) {
            if ((ctor->second.variantName == "Some" ||
                 ctor->second.variantName == "Ok") &&
                call->args.size() == 1) {
                return resolveViewSources(call->args.front().get());
            }
            if (ctor->second.variantName == "Fail" ||
                ctor->second.variantName == "None") {
                return ViewSourceExpr{};
            }
            return std::nullopt;
        }

        const FunctionSignature* signature = nullptr;
        std::optional<MethodSignature> methodSignature;
        const Expr* receiverExpr = nullptr;
        std::string memberName;

        if (auto* calleeIdent = dynamic_cast<const IdentExpr*>(call->callee.get())) {
            signature = lookupFunctionSignature(calleeIdent->name);
        } else if (auto* member = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            receiverExpr = member->object.get();
            memberName = member->member;
            if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
                const auto sym = lookupSymbol(objectIdent->name);
                if (sym && sym->kind == SymbolKind::Module && sym->moduleInfo) {
                    const auto exported = sym->moduleInfo->exportedItems.find(member->member);
                    if (exported != sym->moduleInfo->exportedItems.end() &&
                        exported->second.kind == SymbolKind::Function &&
                        exported->second.functionSignature.has_value()) {
                        signature = &*exported->second.functionSignature;
                        receiverExpr = nullptr; // qualified fn, no receiver
                    }
                }
            }
            if (!signature) {
                // Static associated function (`Holder.make(...)`):
                // no receiver input, explicit arguments are the
                // source indices.
                if (const FunctionSignature* associated =
                        lookupCallableSignature(call->callee.get());
                    associated &&
                    !associated->receiverType.has_value()) {
                    signature = associated;
                    receiverExpr = nullptr;
                }
            }
            if (!signature) {
                methodSignature = lookupMethodSignature(call->callee.get());
            }
        }

        if (methodSignature.has_value()) {
            if (methodSignature->viewReturnFromReceiver) {
                return resolveViewSources(receiverExpr);
            }
            // Builtin element move-out: `pop`/`remove`/
            // `replace` hand back an element the receiver
            // held, so a closure element carries exactly the
            // receiver place's implicit provenance;
            // `try_push` hands the argument back on failure.
            // Without this the result provenance was unknown
            // and returning a popped closure was CAT0202
            // even when the container came from a parameter.
            if (methodSignature->isBuiltin &&
                (methodSignature->name == "pop" ||
                 methodSignature->name == "remove" ||
                 methodSignature->name == "replace")) {
                return resolveViewSources(receiverExpr);
            }
            if (methodSignature->isBuiltin &&
                methodSignature->name == "try_push" &&
                !call->args.empty()) {
                return resolveViewSources(call->args[0].get());
            }
            if (methodSignature->viewReturnSourceArg.has_value()) {
                const size_t sourceIndex =
                    *methodSignature->viewReturnSourceArg;
                if (sourceIndex < call->args.size()) {
                    return resolveViewSources(
                        call->args[sourceIndex].get());
                }
                return std::nullopt;
            }
            signature = &methodSignature->function;
        }

        if (!signature && !methodSignature.has_value()) {
            // Calling a closure value (union integration batch 32):
            // the result may borrow from the closure's own
            // captures and from every provenance-carrying
            // argument, so its implicit provenance is that
            // union -- `wrap(m) { return m() }` borrows
            // from parameter `m`, exactly as returning `m`
            // itself would, and the caller guards `m`'s
            // owner while the result lives. An unproven
            // callee or carrying argument stays unproven:
            // the escape rules reject it by name instead of
            // guessing a source.
            const ResolvedType* resultType =
                lookupExprType(expr);
            const ResolvedType* calleeType =
                lookupExprType(call->callee.get());
            if (!resultType ||
                !typeMayCarryFnProvenance(*resultType) ||
                !calleeType ||
                !typeContainsFnNominal(*calleeType)) {
                return std::nullopt;
            }
            auto joined =
                resolveViewSources(call->callee.get());
            if (!joined.has_value() || joined->unknown) {
                return std::nullopt;
            }
            for (const auto& arg : call->args) {
                const ResolvedType* argType =
                    lookupExprType(arg.get());
                if (!argType ||
                    !typeMayCarryFnProvenance(*argType)) {
                    continue;
                }
                const auto source =
                    resolveViewSources(arg.get());
                if (!source.has_value() || source->unknown) {
                    return std::nullopt;
                }
                joined = unionViewSources(std::move(*joined),
                                          *source);
            }
            return joined;
        }
        if (!signature || signature->externalInfo.has_value() ||
            !typeMayCarryFnProvenance(signature->returnType)) {
            // A foreign result or a non-carrier return: no
            // proven source expression.
            return std::nullopt;
        }
        if (!signature->hasViewReturnSourceSummary() &&
            !signature->scopeReturnSourceParam.has_value() &&
            signature->identity.empty() &&
            !(methodSignature.has_value() &&
              !methodSignature->contractName.empty())) {
            return std::nullopt;
        }
        // A may-carry return (`T`) seeds no conservative
        // summary (see deriveConservativeViewReturnSource),
        // but the call term still names the callee identity
        // so evaluation applies its proven body equation;
        // the fixed fallback below is every may-carry input,
        // the complete conservative set if that equation is
        // unproven.

        // One input expression per callee parameter index:
        // a method's receiver is index 0 and explicit
        // argument k - 1 is index k; a free function's
        // argument k is index k. An input whose own
        // provenance is unknown is recorded unknown and only
        // poisons the result if the callee summary selects
        // it, so forwarding `inner(ref a, local)` stays exact
        // when `inner` never returns its second input.
        ViewSourceExpr::CallTerm term;
        const bool isMethod = methodSignature.has_value();
        if (isMethod) {
            const auto receiver = resolveViewSources(receiverExpr);
            ViewSourceExpr unknown;
            unknown.unknown = true;
            term.inputs.push_back(receiver.value_or(unknown));
        }
        for (const auto& arg : call->args) {
            const auto input = resolveViewSources(arg.get());
            ViewSourceExpr unknown;
            unknown.unknown = true;
            term.inputs.push_back(input.value_or(unknown));
        }

        // The term names the callee so evaluation can use
        // its return equation at this instantiation: a
        // local or imported declaration by identity (with
        // the call's type arguments), a contract dispatch
        // through a bound by contract + receiver pattern.
        // The signature's current may-set rides along as
        // the complete conservative fallback for any
        // dispatch evaluation cannot resolve -- a generic
        // receiver in the enclosing definition, an
        // implementation whose equation is unproven, a
        // recursion cap. Narrowing is only ever claimed
        // from the resolved implementation's own equation.
        term.hasFixedSources = true;
        if (signature->hasViewReturnSourceSummary()) {
            const auto sources = signature->viewReturnSources();
            term.fixedSources.assign(sources.begin(), sources.end());
        } else if (!signature->scopeReturnSourceParam.has_value()) {
            const size_t offset =
                signature->receiverType.has_value() ? 1 : 0;
            if (signature->receiverType.has_value() &&
                typeMayCarryFnProvenance(
                    *signature->receiverType)) {
                term.fixedSources.push_back(0);
            }
            for (size_t i = 0; i < signature->paramTypes.size();
                 ++i) {
                if (typeMayCarryFnProvenance(
                        signature->paramTypes[i])) {
                    term.fixedSources.push_back(offset + i);
                }
            }
        } else if (signature->scopeReturnSourceParam.has_value() &&
                   *signature->scopeReturnSourceParam != SIZE_MAX) {
            // Scoped-view return with no carrier summary:
            // the one parameter sharing the scope name
            // (a method's scope index counts explicit
            // arguments, hence the receiver offset).
            term.fixedSources.push_back(
                *signature->scopeReturnSourceParam +
                (isMethod ? 1 : 0));
        }
        const bool isDispatch =
            methodSignature.has_value() &&
            signature->identity.empty() &&
            !methodSignature->contractName.empty();
        if (isDispatch) {
            term.isContractDispatch = true;
            term.contractName = methodSignature->contractName;
            term.contractIdentity =
                methodSignature->contractIdentity;
            term.methodName = memberName;
            term.receiverType = referentType(receiverExpr);
            if (term.receiverType.has_value()) {
                term.contractArgs = boundContractArgs(
                    *term.receiverType, term.contractName,
                    term.contractIdentity, term.methodName);
            }
        } else if (!signature->identity.empty()) {
            term.calleeIdentity = signature->identity;
            if (const auto instantiation =
                    analysisResult.callInstantiations.find(call);
                instantiation !=
                analysisResult.callInstantiations.end()) {
                term.calleeTypeArgs =
                    instantiation->second.typeArgs;
            } else if (isMethod) {
                term.calleeTypeArgs =
                    deriveMethodTypeArgs(*signature, receiverExpr);
            }
        }
        ViewSourceExpr result;
        result.calls.push_back(std::move(term));
        return result;
    }

    if (auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        // An operator method is a dispatch like any other:
        // `x + other` through a bound contract, or on a
        // generic implementation, returns a carrier whose
        // sources are the resolved implementation's
        // equation applied to the two operands. Without
        // this term the result's provenance was unknown,
        // which rejected every bound-operator return and
        // left a local carrier binding unguarded.
        const FunctionSignature* signature =
            lookupOperatorSignature(expr);
        if (!signature || signature->externalInfo.has_value() ||
            !typeMayCarryFnProvenance(signature->returnType) ||
            !signature->hasViewReturnSourceSummary()) {
            return std::nullopt;
        }
        const std::string methodName =
            binary->op == "+"   ? "add"
            : binary->op == "-" ? "sub"
            : binary->op == "*" ? "mul"
            : binary->op == "/" ? "div"
                                : "";
        if (methodName.empty()) {
            return std::nullopt;
        }
        ViewSourceExpr::CallTerm term;
        for (const Expr* operand :
             {binary->left.get(), binary->right.get()}) {
            const auto input = resolveViewSources(operand);
            ViewSourceExpr unknown;
            unknown.unknown = true;
            term.inputs.push_back(input.value_or(unknown));
        }
        term.hasFixedSources = true;
        const auto sources = signature->viewReturnSources();
        term.fixedSources.assign(sources.begin(), sources.end());
        if (signature->identity.empty() &&
            !signature->contractName.empty()) {
            term.isContractDispatch = true;
            term.contractName = signature->contractName;
            term.contractIdentity = signature->contractIdentity;
            term.methodName = methodName;
            term.receiverType = referentType(binary->left.get());
            if (term.receiverType.has_value()) {
                term.contractArgs = boundContractArgs(
                    *term.receiverType, term.contractName,
                    term.contractIdentity, term.methodName);
            }
        } else if (!signature->identity.empty()) {
            term.calleeIdentity = signature->identity;
            term.calleeTypeArgs = deriveMethodTypeArgs(
                *signature, binary->left.get());
        }
        ViewSourceExpr result;
        result.calls.push_back(std::move(term));
        return result;
    }

    return std::nullopt;
}

bool SemanticAnalyzer::typeContainsFnNominal(
    const ResolvedType& type) const {
    std::unordered_map<std::string, int> visiting;
    const std::function<bool(const ResolvedType&, int)> contains =
        [&](const ResolvedType& candidate, int depth) -> bool {
        if (candidate.name == "Fn") {
            return true;
        }
        if (candidate.name == "Id") {
            return false;
        }
        const std::string key = candidate.describeQualified();
        const auto seen = visiting.find(key);
        if (seen != visiting.end() && seen->second <= depth) {
            return false;
        }
        visiting[key] = depth;
        for (const ResolvedType& param : candidate.params) {
            if (contains(param, depth)) {
                return true;
            }
        }
        if (depth >= 128) {
            return false;
        }
        if (const ShapeInfo* shape =
                lookupShapeForType(candidate)) {
            const auto bindings = buildTypeBindings(
                shape->typeParams, candidate.params);
            for (const auto& [fieldName, fieldType] :
                 shape->fields) {
                (void)fieldName;
                if (contains(
                        substituteType(fieldType, bindings),
                        depth + 1)) {
                    return true;
                }
            }
        }
        if (const ChoiceInfo* choice =
                lookupChoiceForType(candidate)) {
            const auto bindings = buildTypeBindings(
                choice->typeParams, candidate.params);
            for (const auto& [tag, variant] : choice->variants) {
                (void)tag;
                for (const ResolvedType& payload :
                     variant.payloadTypes) {
                    if (contains(
                            substituteType(payload, bindings),
                            depth + 1)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    return contains(type, 0);
}

bool SemanticAnalyzer::typeMayCarryFnProvenance(
    const ResolvedType& type) const {
    return typeMayCarryBorrow(type) || typeContainsFnNominal(type);
}

namespace {

// Root place of a store target: strip member/index/borrow
// projections to the ident that owns the place, if any.
const IdentExpr* storeTargetRoot(const Expr* target) {
    const Expr* root = target;
    while (root) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(root)) {
            root = member->object.get();
        } else if (const auto* index =
                       dynamic_cast<const IndexExpr*>(root)) {
            root = index->object.get();
        } else if (const auto* borrow =
                       dynamic_cast<const BorrowExpr*>(root)) {
            root = borrow->target.get();
        } else {
            break;
        }
    }
    return dynamic_cast<const IdentExpr*>(root);
}

} // namespace

void SemanticAnalyzer::recordProvenanceStore(
    const Expr* target, const Expr* value,
    const AstNode* node) {
    if (!target || !value || !currentFunction) {
        return;
    }
    const ResolvedType* valueType = lookupExprType(value);
    if (!valueType || !typeMayCarryFnProvenance(*valueType)) {
        return;
    }
    // The slot written must itself be able to hold implicit
    // provenance: a plain copy out of a borrow into a plain
    // slot (`a = p` where `a: ref mut Point`, `p: ref
    // Point`) binds no owner, however fn-containing the
    // surrounding aggregate is.
    if (const ResolvedType* targetType =
            lookupExprType(target)) {
        ResolvedType slotType = *targetType;
        if (slotType.viewKind == "ref mut" ||
            slotType.viewKind == "ref") {
            if (const auto pointee =
                    refMutPointeeType(slotType)) {
                slotType = *pointee;
            } else {
                slotType.viewKind.clear();
                slotType.viewScope.clear();
            }
        }
        if (!typeMayCarryFnProvenance(slotType)) {
            return;
        }
    }
    // A borrow-capture closure stored anywhere is already
    // CAT0114 at the store site; its stack environment
    // cannot cross a frame however exact its provenance.
    if (valueType->name == "Fn" &&
        valueType->category == TypeCategory::View) {
        return;
    }
    const IdentExpr* root = storeTargetRoot(target);
    const auto symbol =
        root ? lookupSymbol(root->name) : nullptr;
    if (!symbol || symbol->kind != SymbolKind::Variable) {
        return;
    }
    const auto sources = resolveViewSources(value);
    const bool unknown =
        !sources.has_value() || sources->unknown;
    if (symbol->isStatic) {
        reportError(
            node,
            "This closure cannot be stored in static `" +
                root->name +
                "`: it captures a borrowed value whose owner "
                "cannot be tracked for the whole program. "
                "Hint: capture the owning value with `move` "
                "instead of a view of it, or keep the closure "
                "in a local container.",
            "CAT0202");
        return;
    }
    // Write through a carrier binding (`cell = closure`
    // where `cell: ref mut fn` came from `pool.get_mut(id)`
    // or `table.get_mut(ref key)`): the place written is
    // the parameter storage the carrier borrows.
    if (symbol->origin != BindingOrigin::Parameter &&
        symbol->type.viewKind == "ref mut" &&
        symbol->viewSources.has_value() &&
        !symbol->viewSources->params.empty() &&
        !symbol->viewSources->unknown) {
        for (const size_t place : symbol->viewSources->params) {
            if (unknown) {
                reportError(
                    node,
                    "This closure cannot be stored through a "
                    "parameter: the compiler cannot prove "
                    "which parameter it borrows from, so its "
                    "owner could be gone when it is called. "
                    "Hint: capture the owning value with "
                    "`move` instead of a view of it, or "
                    "derive the closure from one of this "
                    "function's parameters.",
                    "CAT0202");
            }
            auto& equation = currentStoreEffectEquations[place];
            ViewSourceExpr joined =
                sources.value_or(ViewSourceExpr{});
            if (!sources.has_value()) {
                joined.unknown = true;
            }
            equation.sources = unionViewSources(
                std::move(equation.sources), joined);
            if (!equation.node) {
                equation.node = node;
            }
        }
        return;
    }
    if (symbol->origin == BindingOrigin::Parameter) {
        // Which parameter place is this? The symbol's own
        // provenance names itself when it may carry one; a
        // plain container parameter (`fs: ref mut Vec[fn]`)
        // is seeded the same way, so read the index back.
        std::optional<size_t> targetParam;
        if (symbol->viewSources.has_value() &&
            symbol->viewSources->params.size() == 1) {
            targetParam = *symbol->viewSources->params.begin();
        }
        if (!targetParam.has_value()) {
            return;
        }
        if (unknown) {
            reportError(
                node,
                "This closure cannot be stored through a "
                "parameter: the compiler cannot prove which "
                "parameter it borrows from, so its owner "
                "could be gone when it is called. Hint: "
                "capture the owning value with `move` "
                "instead of a view of it, or derive the "
                "closure from one of this function's "
                "parameters.",
                "CAT0202");
            ViewSourceExpr poison;
            poison.unknown = true;
            auto& equation =
                currentStoreEffectEquations[*targetParam];
            equation.sources = unionViewSources(
                std::move(equation.sources), poison);
            equation.node = node;
            return;
        }
        auto& equation =
            currentStoreEffectEquations[*targetParam];
        equation.sources = unionViewSources(
            std::move(equation.sources), *sources);
        if (const auto* valueIdent =
                dynamic_cast<const IdentExpr*>(value)) {
            if (const auto valueSymbol =
                    lookupSymbol(valueIdent->name);
                valueSymbol &&
                !valueSymbol->backendBindingKey.empty()) {
                equation.sourceLocalKeys.push_back(
                    valueSymbol->backendBindingKey);
            }
        }
        if (!equation.node) {
            equation.node = node;
        }
        return;
    }
    // Local place: union into the binding so a later
    // return or parameter store of the local carries the
    // stored value's sources. An unknown source poisons
    // the local exactly like an unknown carrier binding.
    if (!symbol->backendBindingKey.empty()) {
        ViewSourceExpr joined = sources.value_or(ViewSourceExpr{});
        if (!sources.has_value()) {
            joined.unknown = true;
        }
        auto& local =
            currentLocalStoreSources[symbol->backendBindingKey];
        local = unionViewSources(std::move(local), joined);
        if (const auto* valueIdent =
                dynamic_cast<const IdentExpr*>(value)) {
            if (const auto valueSymbol =
                    lookupSymbol(valueIdent->name);
                valueSymbol &&
                !valueSymbol->backendBindingKey.empty() &&
                valueSymbol->backendBindingKey !=
                    symbol->backendBindingKey) {
                currentLocalStoreSourceKeys
                    [symbol->backendBindingKey]
                        .push_back(
                            valueSymbol->backendBindingKey);
            }
        }
    }
    if (symbol->viewSources.has_value() || unknown) {
        ViewSourceExpr joined = sources.value_or(ViewSourceExpr{});
        if (!sources.has_value()) {
            joined.unknown = true;
        }
        if (symbol->viewSources.has_value()) {
            symbol->viewSources = unionViewSources(
                std::move(*symbol->viewSources), joined);
        } else {
            symbol->viewSources = std::move(joined);
        }
    }
}

void SemanticAnalyzer::recordCallStoreEffects(
    const CallExpr* call) {
    if (!call || !currentFunction) {
        return;
    }
    if (analysisResult.choiceConstructors.contains(call)) {
        return;
    }
    const auto* member =
        dynamic_cast<const MemberExpr*>(call->callee.get());
    std::optional<MethodSignature> methodSignature;
    const FunctionSignature* signature = nullptr;
    const Expr* receiverExpr = nullptr;
    if (member) {
        methodSignature = lookupMethodSignature(call->callee.get());
        if (methodSignature.has_value()) {
            signature = &methodSignature->function;
            receiverExpr = member->object.get();
        } else if (const FunctionSignature* associated =
                       lookupCallableSignature(call->callee.get());
                   associated &&
                   !associated->receiverType.has_value()) {
            signature = associated;
        } else {
            // Qualified module fn (`api.store(...)`).
            signature = lookupCallableSignature(call->callee.get());
        }
    } else if (const auto* calleeIdent =
                   dynamic_cast<const IdentExpr*>(
                       call->callee.get())) {
        const auto calleeSymbol = lookupSymbol(calleeIdent->name);
        if (!calleeSymbol ||
            calleeSymbol->kind == SymbolKind::Function) {
            signature = lookupFunctionSignature(calleeIdent->name);
        }
    }
    // Builtin storing methods keep the argument in the
    // receiver place.
    if (methodSignature.has_value() &&
        methodSignature->isBuiltin) {
        const std::string& name = methodSignature->name;
        const auto storeArg = [&](size_t index) {
            if (receiverExpr && index < call->args.size()) {
                recordProvenanceStore(
                    receiverExpr, call->args[index].get(), call);
            }
        };
        if (name == "push" || name == "try_push" ||
            name == "alloc" || name == "try_alloc") {
            storeArg(0);
        } else if (name == "insert") {
            storeArg(0);
            storeArg(1);
        } else if (name == "replace") {
            storeArg(1);
        }
        return;
    }
    const bool isMethod = methodSignature.has_value();
    const auto inputExpr = [&](size_t paramIndex) -> const Expr* {
        if (isMethod && paramIndex == 0) {
            return receiverExpr;
        }
        const size_t argIndex =
            isMethod ? paramIndex - 1 : paramIndex;
        return argIndex < call->args.size()
            ? call->args[argIndex].get()
            : nullptr;
    };
    if (signature && !signature->externalInfo.has_value() &&
        signature->storeEffectsProven) {
        // Compose the callee's proven store effects onto
        // the argument places: the stored value's sources
        // are this body's provenance of the callee's source
        // inputs. An unproven source input poisons the
        // effect exactly like an unproven return input.
        for (const auto& [targetParam, effect] :
             signature->storeEffects) {
            const Expr* target = inputExpr(targetParam);
            if (!target) {
                continue;
            }
            ViewSourceExpr joined;
            joined.staticClaims = effect.staticClaims;
            bool unknown = false;
            for (const size_t sourceParam : effect.sources) {
                const Expr* input = inputExpr(sourceParam);
                const auto inputSources =
                    input ? resolveViewSources(input)
                          : std::nullopt;
                if (!inputSources.has_value() ||
                    inputSources->unknown) {
                    unknown = true;
                    continue;
                }
                joined = unionViewSources(
                    std::move(joined), *inputSources);
            }
            if (unknown) {
                joined.unknown = true;
            }
            // Route through the place recorder by storing a
            // synthetic equation: reuse its target handling
            // with the composed sources already resolved.
            const IdentExpr* root = storeTargetRoot(target);
            const auto symbol =
                root ? lookupSymbol(root->name) : nullptr;
            if (!symbol ||
                symbol->kind != SymbolKind::Variable) {
                continue;
            }
            if (symbol->isStatic) {
                reportError(
                    call,
                    "This closure cannot be stored in static `" +
                        root->name +
                        "` through a call: it captures a "
                        "borrowed value whose owner cannot be "
                        "tracked for the whole program. Hint: "
                        "capture the owning value with `move` "
                        "instead of a view of it, or keep the "
                        "closure in a local container.",
                    "CAT0202");
                continue;
            }
            if (symbol->origin == BindingOrigin::Parameter) {
                std::optional<size_t> place;
                if (symbol->viewSources.has_value() &&
                    symbol->viewSources->params.size() == 1) {
                    place =
                        *symbol->viewSources->params.begin();
                }
                if (!place.has_value()) {
                    continue;
                }
                if (joined.unknown) {
                    reportError(
                        call,
                        "This closure cannot be stored through "
                        "a parameter: the compiler cannot prove "
                        "which parameter it borrows from, so "
                        "its owner could be gone when it is "
                        "called. Hint: capture the owning "
                        "value with `move` instead of a view "
                        "of it, or derive the closure from one "
                        "of this function's parameters.",
                        "CAT0202");
                }
                auto& equation =
                    currentStoreEffectEquations[*place];
                equation.sources = unionViewSources(
                    std::move(equation.sources), joined);
                if (!equation.node) {
                    equation.node = call;
                }
            } else if (!symbol->backendBindingKey.empty()) {
                auto& local = currentLocalStoreSources
                    [symbol->backendBindingKey];
                local = unionViewSources(
                    std::move(local), joined);
                if (symbol->viewSources.has_value() ||
                    joined.unknown) {
                    if (symbol->viewSources.has_value()) {
                        symbol->viewSources = unionViewSources(
                            std::move(*symbol->viewSources),
                            joined);
                    } else {
                        symbol->viewSources = joined;
                    }
                }
            }
        }
        return;
    }
    if (signature && !signature->externalInfo.has_value() &&
        !signature->identity.empty()) {
        // A named callee whose body summary is not proven
        // yet (declared later, recursive, or an import the
        // export walk has not summarized): record the
        // forwarding symbolically and let the fixpoint
        // compose the callee's exact store effects, so a
        // call-only helper does not over-guard its caller.
        std::vector<ViewSourceExpr> inputs;
        std::vector<std::string> inputLocalKeys;
        const size_t inputCount =
            (isMethod ? 1 : 0) + call->args.size();
        for (size_t i = 0; i < inputCount; ++i) {
            const Expr* input = inputExpr(i);
            const auto resolved =
                input ? resolveViewSources(input) : std::nullopt;
            ViewSourceExpr expr =
                resolved.value_or(ViewSourceExpr{});
            if (!resolved.has_value()) {
                expr.unknown = true;
            }
            inputs.push_back(std::move(expr));
            std::string key;
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(input)) {
                if (const auto inputSymbol =
                        lookupSymbol(ident->name)) {
                    key = inputSymbol->backendBindingKey;
                }
            }
            inputLocalKeys.push_back(std::move(key));
        }
        for (size_t i = 0; i < inputCount; ++i) {
            const Expr* target = inputExpr(i);
            const ResolvedType* targetType =
                target ? lookupExprType(target) : nullptr;
            if (!targetType ||
                targetType->viewKind != "ref mut" ||
                !typeContainsFnNominal(*targetType)) {
                continue;
            }
            StoreForward forward;
            forward.calleeIdentity = signature->identity;
            forward.targetParam = i;
            forward.inputs = inputs;
            forward.inputLocalKeys = inputLocalKeys;
            forward.node = call;
            const IdentExpr* root = storeTargetRoot(target);
            const auto symbol =
                root ? lookupSymbol(root->name) : nullptr;
            if (!symbol ||
                symbol->kind != SymbolKind::Variable) {
                continue;
            }
            if (symbol->isStatic) {
                reportError(
                    call,
                    "This closure cannot be stored in static `" +
                        root->name +
                        "` through a call: it captures a "
                        "borrowed value whose owner cannot be "
                        "tracked for the whole program. Hint: "
                        "capture the owning value with `move` "
                        "instead of a view of it, or keep the "
                        "closure in a local container.",
                    "CAT0202");
                continue;
            }
            if (symbol->origin == BindingOrigin::Parameter) {
                if (symbol->viewSources.has_value() &&
                    symbol->viewSources->params.size() == 1) {
                    auto& equation = currentStoreEffectEquations
                        [*symbol->viewSources->params.begin()];
                    equation.forwards.push_back(std::move(forward));
                    if (!equation.node) {
                        equation.node = call;
                    }
                }
            } else if (!symbol->backendBindingKey.empty()) {
                currentLocalStoreForwards
                    [symbol->backendBindingKey]
                        .push_back(std::move(forward));
            }
        }
        return;
    }
    // Unknown callee (closure call, contract dispatch, an
    // unproven import, foreign): it may store any
    // fn/carrier argument into any `ref mut` container
    // argument, and may store its own captures there too.
    // Record that conservatively; a proven callee above
    // already returned with its exact effects.
    std::vector<const Expr*> targets;
    std::vector<const Expr*> values;
    const auto classify = [&](const Expr* expr) {
        const ResolvedType* type = lookupExprType(expr);
        if (!type) {
            return;
        }
        if (type->viewKind == "ref mut" &&
            typeContainsFnNominal(*type)) {
            targets.push_back(expr);
        }
        if (typeMayCarryFnProvenance(*type)) {
            values.push_back(expr);
        }
    };
    if (receiverExpr) {
        classify(receiverExpr);
    }
    for (const auto& arg : call->args) {
        classify(arg.get());
    }
    if (const auto* calleeIdent =
            dynamic_cast<const IdentExpr*>(call->callee.get())) {
        const auto calleeSymbol = lookupSymbol(calleeIdent->name);
        if (calleeSymbol &&
            calleeSymbol->kind == SymbolKind::Variable &&
            typeContainsFnNominal(calleeSymbol->type)) {
            values.push_back(call->callee.get());
        }
    }
    for (const Expr* target : targets) {
        for (const Expr* value : values) {
            if (value != target) {
                recordProvenanceStore(target, value, call);
            }
        }
    }
}

void SemanticAnalyzer::recordViewReturnSources(const Expr* value,
                                               const AstNode* node) {
    if (!currentViewReturnNode) {
        currentViewReturnNode = node;
    }
    const auto sources = value ? resolveViewSources(value) : std::nullopt;
    if (!sources.has_value() && value &&
        lookupExprType(value) && lookupExprType(value)->isUnknown()) {
        // The value already carries its root diagnostic (for
        // example `return a + b` on `Str` operands, rejected
        // at the operator with the owned-`String` tutor); a
        // second generic provenance error would only bury it.
        // The equation stays unknown, so callers keep the
        // conservative summary for this already-rejected body.
        currentViewReturnSources.unknown = true;
        currentViewReturnSeen = true;
        return;
    }
    if (!sources.has_value()) {
        // A return type that only may carry a borrow (a
        // generic `T`) is not an escape in the definition:
        // `T` may be owned, and an unproven equation simply
        // keeps the conservative caller summary. Only a
        // definite carrier return owes CAT0114 here, and a
        // definite fn-containing return owes CAT0202: its
        // implicit provenance cannot be proven from a
        // parameter source.
        if (currentSignature &&
            typeContainsFnNominal(currentSignature->returnType)) {
            reportError(
                node,
                "This closure escapes its owner: it holds a view of a source the compiler cannot prove which parameter it borrows from, so its owner could be gone when it is called. Hint: capture the owning value itself with `move`, or derive the closure from one of this function's parameters.",
                "CAT0202");
        } else if (!currentSignature ||
                   typeCarriesBorrow(
                       currentSignature->returnType)) {
            reportError(
                node,
                "Returned ref value must come from one of the function's ref parameters. Hint: return a view derived from a ref parameter, or return an owned `String` copy (`view.to_string()`) instead.",
                "CAT0114");
        }
        currentViewReturnSources.unknown = true;
        currentViewReturnSeen = true;
        return;
    }
    currentViewReturnSources =
        unionViewSources(std::move(currentViewReturnSources), *sources);
    currentViewReturnSeen = true;
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(value)) {
        if (const auto symbol = lookupSymbol(ident->name);
            symbol && !symbol->backendBindingKey.empty()) {
            currentReturnedLocalKeys.push_back(
                symbol->backendBindingKey);
        }
    }
}

void SemanticAnalyzer::refineViewReturnSummaries() {
    if (viewReturnEquations.empty() &&
        storeEffectEquations.empty()) {
        return;
    }
    // Attach each proven-shape equation to every recorded
    // copy of its declaration signature first: evaluation
    // of a forwarding equation reads the callee's equation
    // from its signature, and per-call specialization later
    // re-evaluates the same equation at concrete type
    // arguments. An unknown equation (a return already
    // reported at record time) is not attached, so callers
    // keep the conservative summary instead of inheriting
    // the poison and reporting a second escape.
    for (const auto& [identity, equation] : viewReturnEquations) {
        if (!equation.seen || equation.sources.unknown) {
            continue;
        }
        const auto attach = [&](FunctionSignature& signature) {
            if (signature.identity == identity) {
                signature.viewReturnSourceExpr = equation.sources;
            }
        };
        for (auto& [fn, signature] :
             analysisResult.functionSignatures) {
            (void)fn;
            attach(signature);
        }
        for (auto& [name, signature] :
             analysisResult.functionsByName) {
            (void)name;
            attach(signature);
        }
        for (auto& [callee, method] :
             analysisResult.callMethodSignatures) {
            (void)callee;
            attach(method.function);
        }
        for (auto& [expr, signature] :
             analysisResult.callOperatorSignatures) {
            (void)expr;
            attach(signature);
        }
        for (auto& [callee, signature] :
             analysisResult.callFunctionSignatures) {
            (void)callee;
            attach(signature);
        }
    }
    // Implicit fn provenance store effects: evaluate every
    // recorded effect equation to its least fixpoint.
    // Direct stores name parameter sources; forwarding
    // stores compose the callee's effect for the target
    // place over this body's input provenance; a callee
    // with no proven summary (an unproven import) keeps
    // the conservative every-may-carry-input set. Sets
    // only grow, so iteration terminates.
    struct EvaluatedStore {
        std::set<size_t> sources;
        std::set<std::string> staticClaims;
        bool unknown = false;
        bool proven = true;
    };
    std::map<std::string, std::map<size_t, EvaluatedStore>>
        evaluatedEffects;
    std::map<std::string,
             std::unordered_map<std::string, EvaluatedStore>>
        evaluatedLocals;
    const auto declarationBindings =
        [this](const std::string& identity) {
            std::unordered_map<std::string, ResolvedType>
                bindings;
            std::vector<BoundInfo> bounds;
            if (const FunctionSignature* declaration =
                    findSignatureByIdentity(identity)) {
                for (const auto& param :
                     declaration->typeParams) {
                    ResolvedType generic;
                    generic.name = param;
                    generic.category = TypeCategory::Owned;
                    generic.isGeneric = true;
                    bindings[param] = generic;
                }
                bounds = declaration->bounds;
            }
            return std::pair{bindings, bounds};
        };
    const auto evaluateInput =
        [&](const std::string& identity,
            const ViewSourceExpr& expr,
            const std::string& localKey,
            EvaluatedStore& out) {
            const auto [bindings, bounds] =
                declarationBindings(identity);
            bool stable = true;
            const auto evaluated = evaluateViewSourceEquation(
                expr, bindings, bounds, {}, &stable);
            if (!stable || !evaluated.has_value()) {
                out.unknown = true;
            } else {
                out.sources.insert(evaluated->sources.begin(),
                                   evaluated->sources.end());
                out.staticClaims.insert(
                    evaluated->staticClaims.begin(),
                    evaluated->staticClaims.end());
            }
            if (!localKey.empty()) {
                const auto& local =
                    evaluatedLocals[identity][localKey];
                out.sources.insert(local.sources.begin(),
                                   local.sources.end());
                out.staticClaims.insert(
                    local.staticClaims.begin(),
                    local.staticClaims.end());
                out.unknown = out.unknown || local.unknown;
            }
        };
    for (int round = 0; round < 256; ++round) {
        bool changed = false;
        const auto mergeInto =
            [&](EvaluatedStore& target,
                const EvaluatedStore& add) {
                const size_t beforeSources =
                    target.sources.size();
                const size_t beforeClaims =
                    target.staticClaims.size();
                const bool beforeUnknown = target.unknown;
                const bool beforeProven = target.proven;
                target.sources.insert(add.sources.begin(),
                                      add.sources.end());
                target.staticClaims.insert(
                    add.staticClaims.begin(),
                    add.staticClaims.end());
                target.unknown = target.unknown || add.unknown;
                target.proven = target.proven && add.proven;
                changed = changed ||
                    target.sources.size() != beforeSources ||
                    target.staticClaims.size() != beforeClaims ||
                    target.unknown != beforeUnknown ||
                    target.proven != beforeProven;
            };
        for (const auto& [identity, record] :
             storeEffectEquations) {
            const auto evalForward =
                [&](const StoreForward& forward,
                    EvaluatedStore& out) {
                    const auto calleeRecord =
                        storeEffectEquations.find(
                            forward.calleeIdentity);
                    if (calleeRecord ==
                        storeEffectEquations.end()) {
                        const FunctionSignature* callee =
                            findSignatureByIdentity(
                                forward.calleeIdentity);
                        if (callee &&
                            callee->storeEffectsProven) {
                            const auto effect =
                                callee->storeEffects.find(
                                    forward.targetParam);
                            if (effect !=
                                callee->storeEffects.end()) {
                                for (const size_t source :
                                     effect->second.sources) {
                                    if (source <
                                        forward.inputs.size()) {
                                        evaluateInput(
                                            identity,
                                            forward.inputs[source],
                                            source <
                                                    forward
                                                        .inputLocalKeys
                                                        .size()
                                                ? forward
                                                      .inputLocalKeys
                                                          [source]
                                                : std::string{},
                                            out);
                                    }
                                }
                                out.staticClaims.insert(
                                    effect->second.staticClaims
                                        .begin(),
                                    effect->second.staticClaims
                                        .end());
                            }
                            return;
                        }
                        // Unproven callee: it may store any
                        // may-carry input into the target.
                        out.proven = false;
                        for (size_t i = 0;
                             i < forward.inputs.size(); ++i) {
                            if (!forward.inputs[i].unknown ||
                                !forward.inputLocalKeys[i]
                                     .empty()) {
                                evaluateInput(
                                    identity, forward.inputs[i],
                                    forward.inputLocalKeys[i],
                                    out);
                            }
                        }
                        return;
                    }
                    const EvaluatedStore& calleeEffect =
                        evaluatedEffects[forward.calleeIdentity]
                                        [forward.targetParam];
                    if (calleeEffect.unknown) {
                        out.unknown = true;
                    }
                    out.proven =
                        out.proven && calleeEffect.proven;
                    for (const size_t source :
                         calleeEffect.sources) {
                        if (source < forward.inputs.size()) {
                            evaluateInput(
                                identity,
                                forward.inputs[source],
                                source <
                                        forward.inputLocalKeys
                                            .size()
                                    ? forward.inputLocalKeys[source]
                                    : std::string{},
                                out);
                        }
                    }
                    out.staticClaims.insert(
                        calleeEffect.staticClaims.begin(),
                        calleeEffect.staticClaims.end());
                };
            for (const auto& [key, sources] :
                 record.localSources) {
                EvaluatedStore add;
                evaluateInput(identity, sources, "", add);
                mergeInto(evaluatedLocals[identity][key], add);
            }
            for (const auto& [key, sourceKeys] :
                 record.localSourceKeys) {
                for (const std::string& sourceKey : sourceKeys) {
                    mergeInto(
                        evaluatedLocals[identity][key],
                        evaluatedLocals[identity][sourceKey]);
                }
            }
            for (const auto& [key, forwards] :
                 record.localForwards) {
                for (const StoreForward& forward : forwards) {
                    EvaluatedStore add;
                    evalForward(forward, add);
                    mergeInto(evaluatedLocals[identity][key],
                              add);
                }
            }
            for (const auto& [place, equation] :
                 record.effects) {
                EvaluatedStore add;
                evaluateInput(identity, equation.sources, "",
                              add);
                for (const std::string& key :
                     equation.sourceLocalKeys) {
                    mergeInto(
                        add, evaluatedLocals[identity][key]);
                }
                for (const StoreForward& forward :
                     equation.forwards) {
                    evalForward(forward, add);
                }
                mergeInto(evaluatedEffects[identity][place],
                          add);
            }
        }
        if (!changed) {
            break;
        }
    }
    // A returned local container carries whatever was
    // stored into it, including through a forwarding
    // helper declared later: union its evaluated sources
    // into the return equation before evaluation.
    for (auto& [identity, equation] : viewReturnEquations) {
        const auto record = storeEffectEquations.find(identity);
        if (record == storeEffectEquations.end() ||
            equation.sources.unknown) {
            continue;
        }
        for (const std::string& key :
             record->second.returnedLocalKeys) {
            const EvaluatedStore& local =
                evaluatedLocals[identity][key];
            ViewSourceExpr stored;
            stored.params = local.sources;
            stored.staticClaims = local.staticClaims;
            stored.unknown = local.unknown;
            equation.sources = unionViewSources(
                std::move(equation.sources), stored);
        }
        if (equation.sources.unknown) {
            const FunctionSignature* declaration =
                findSignatureByIdentity(identity);
            if (declaration &&
                typeContainsFnNominal(declaration->returnType)) {
                reportError(
                    equation.node,
                    "This closure escapes its owner: it holds a view of a source the compiler cannot prove which parameter it borrows from, so its owner could be gone when it is called. Hint: capture the owning value itself with `move`, or derive the closure from one of this function's parameters.",
                    "CAT0202");
            }
        }
    }
    // Attach the evaluated store effects to every recorded
    // copy of each local declaration signature. A local
    // declaration with no recorded effect is proven to
    // store nothing through its parameters.
    {
        const auto attachEffects =
            [&](FunctionSignature& signature) {
                if (signature.identity.empty() ||
                    !storeEffectEquations.contains(
                        signature.identity)) {
                    return;
                }
                signature.storeEffects.clear();
                signature.storeEffectsProven = true;
                for (const auto& [place, evaluated] :
                     evaluatedEffects[signature.identity]) {
                    FunctionSignature::StoreEffect effect;
                    effect.sources = evaluated.sources;
                    effect.staticClaims =
                        evaluated.staticClaims;
                    signature.storeEffects[place] =
                        std::move(effect);
                    signature.storeEffectsProven =
                        signature.storeEffectsProven &&
                        evaluated.proven && !evaluated.unknown;
                }
            };
        for (auto& [fn, signature] :
             analysisResult.functionSignatures) {
            (void)fn;
            attachEffects(signature);
        }
        for (auto& [name, signature] :
             analysisResult.functionsByName) {
            (void)name;
            attachEffects(signature);
        }
        for (auto& [callee, method] :
             analysisResult.callMethodSignatures) {
            (void)callee;
            attachEffects(method.function);
        }
        for (auto& [expr, signature] :
             analysisResult.callOperatorSignatures) {
            (void)expr;
            attachEffects(signature);
        }
        for (auto& [callee, signature] :
             analysisResult.callFunctionSignatures) {
            (void)callee;
            attachEffects(signature);
        }
    }
    // Evaluate each equation at its own declaration: type
    // parameters stay generic, so a bound dispatch inside
    // keeps the complete conservative set (the definition
    // must hold for every admitted implementation), while
    // a concrete forward (`grab[Holder]`) resolves the one
    // implementation and narrows exactly. Recursion is the
    // evaluator's least fixpoint: only parameters some base
    // return reaches enter the may-set.
    for (const auto& [identity, equation] : viewReturnEquations) {
        if (!equation.seen || equation.sources.unknown) {
            continue;
        }
        const FunctionSignature* declaration =
            findSignatureByIdentity(identity);
        std::unordered_map<std::string, ResolvedType> bindings;
        std::vector<BoundInfo> assumedBounds;
        if (declaration) {
            for (const auto& param : declaration->typeParams) {
                ResolvedType generic;
                generic.name = param;
                generic.category = TypeCategory::Owned;
                generic.isGeneric = true;
                bindings[param] = generic;
            }
            assumedBounds = declaration->bounds;
        }
        bool stable = true;
        const auto evaluated = evaluateViewSourceEquation(
            equation.sources, bindings, assumedBounds, {}, &stable);
        if (!stable) {
            // Backstop cap: keep the conservative summary
            // rather than claiming exactness or an escape.
            continue;
        }
        if (!evaluated.has_value()) {
            // A selected call input is unproven: the returned
            // carrier may borrow a local owner forwarded
            // through the callee, which escapes here. A
            // pending temporary-borrow check at the same
            // return reports the precise temporary message
            // after specialization, so do not duplicate it.
            const bool pendingHere = std::any_of(
                pendingTemporaryBorrows.begin(),
                pendingTemporaryBorrows.end(),
                [&](const PendingTemporaryBorrow& pending) {
                    return pending.suppressNode == equation.node ||
                        pending.node == equation.node;
                });
            if (!pendingHere && declaration &&
                typeContainsFnNominal(declaration->returnType)) {
                reportError(
                    equation.node,
                    "This closure escapes its owner: it holds a view of a source the compiler cannot prove which parameter it borrows from, so its owner could be gone when it is called. Hint: capture the owning value itself with `move`, or derive the closure from one of this function's parameters.",
                    "CAT0202");
            } else if (!pendingHere && declaration &&
                       typeCarriesBorrow(
                           declaration->returnType)) {
                reportError(
                    equation.node,
                    "Returned ref value must come from one of the function's ref parameters. Hint: return a view derived from a ref parameter, or return an owned `String` copy (`view.to_string()`) instead.",
                    "CAT0114");
            }
            if (declaration &&
                !typeCarriesBorrow(declaration->returnType) &&
                !typeContainsFnNominal(declaration->returnType)) {
                // A may-carry return (`Set[T]`, `Maybe[T]`)
                // whose equation is unproven keeps no summary:
                // the conservative signature derivation would
                // guard every generic input at the call site,
                // rejecting owned instantiations whose result
                // borrows nothing (`collect("a".to_string(),
                // ...)`), while a carrier instantiation is
                // already guarded by the caller's candidate
                // set (and container storage of a carrier is
                // rejected at the instantiation). A proven
                // equation still narrows exactly above.
                const auto clearCopy = [&](FunctionSignature& signature) {
                    if (signature.identity == identity) {
                        signature.viewReturnSourceParams.clear();
                        signature.viewReturnSourceProven = false;
                        signature.viewReturnSourceParam.reset();
                        signature.viewReturnSourceExpr.reset();
                        signature.viewReturnStaticClaims.clear();
                        signature.viewReturnSourcePaths.clear();
                    }
                };
                for (auto& [fn, signature] :
                     analysisResult.functionSignatures) {
                    (void)fn;
                    clearCopy(signature);
                }
                for (auto& [name, signature] :
                     analysisResult.functionsByName) {
                    (void)name;
                    clearCopy(signature);
                }
                for (auto& [callee, method] :
                     analysisResult.callMethodSignatures) {
                    (void)callee;
                    clearCopy(method.function);
                }
                for (auto& [expr, signature] :
                     analysisResult.callOperatorSignatures) {
                    (void)expr;
                    clearCopy(signature);
                }
                for (auto& [callee, signature] :
                     analysisResult.callFunctionSignatures) {
                    (void)callee;
                    clearCopy(signature);
                }
            }
            continue;
        }
        const auto refineCopy = [&](FunctionSignature& signature) {
            if (signature.identity == identity) {
                signature.setViewReturnSources(
                    evaluated->sources, true);
                signature.viewReturnStaticClaims =
                    evaluated->staticClaims;
                signature.viewReturnSourcePaths =
                    evaluated->paramPaths;
            }
        };
        for (auto& [fn, signature] :
             analysisResult.functionSignatures) {
            (void)fn;
            refineCopy(signature);
        }
        for (auto& [name, signature] :
             analysisResult.functionsByName) {
            (void)name;
            refineCopy(signature);
        }
        // Method/operator signatures recorded during analysis
        // carry the conservative set; ownership and MIR read
        // those copies, so refine them too.
        for (auto& [callee, method] :
             analysisResult.callMethodSignatures) {
            (void)callee;
            refineCopy(method.function);
        }
        for (auto& [expr, signature] :
             analysisResult.callOperatorSignatures) {
            (void)expr;
            refineCopy(signature);
        }
        for (auto& [callee, signature] :
             analysisResult.callFunctionSignatures) {
            (void)callee;
            refineCopy(signature);
        }
    }
}

void SemanticAnalyzer::specializeCallReturnSources() {
    // Re-evaluate a carrier return equation at one call's
    // instantiation. The result is a complete may-set for
    // that instantiation: dispatch to a concrete receiver
    // resolves the one admitted implementation (overlap
    // rule) and evaluates its equation, so a parameter no
    // resolved implementation returns drops out and its
    // owner may be mutated while the carrier lives. Any
    // unresolved dispatch keeps its complete conservative
    // set inside the evaluation, so the specialized set is
    // never narrower than the proof.
    const auto specialize =
        [this](const FunctionSignature& base,
               const std::unordered_map<std::string, ResolvedType>&
                   bindings,
               const std::vector<BoundInfo>& enclosingBounds = {})
        -> std::optional<ViewSourceEvaluation> {
        if (!base.viewReturnSourceExpr.has_value() ||
            !typeMayCarryFnProvenance(base.returnType)) {
            return std::nullopt;
        }
        std::vector<BoundInfo> assumedBounds = enclosingBounds;
        assumedBounds.insert(assumedBounds.end(),
                             base.enclosingBounds.begin(),
                             base.enclosingBounds.end());
        for (BoundInfo bound : base.bounds) {
            const auto actual = bindings.find(bound.param);
            if (actual != bindings.end()) {
                if (!actual->second.isGeneric) {
                    continue;
                }
                bound.param = actual->second.name;
            }
            for (auto& arg : bound.contractArgs) {
                arg = substituteType(arg, bindings);
            }
            assumedBounds.push_back(std::move(bound));
        }
        bool stable = true;
        auto evaluated = evaluateViewSourceEquation(
            *base.viewReturnSourceExpr, bindings, assumedBounds,
            base.viewReturnCalleeEquations, &stable);
        if (!stable) {
            return std::nullopt;
        }
        return evaluated;
    };
    const auto receiverBindings =
        [this](const FunctionSignature& signature,
               const ResolvedType& actualReceiver)
        -> std::optional<
            std::unordered_map<std::string, ResolvedType>> {
        const FunctionSignature* declaration =
            findSignatureByIdentity(signature.identity);
        const std::optional<ResolvedType> pattern =
            declaration && declaration->receiverType.has_value()
                ? declaration->receiverType
                : signature.receiverType;
        if (!pattern.has_value()) {
            return std::nullopt;
        }
        std::unordered_map<std::string, ResolvedType> bound;
        const std::function<bool(const ResolvedType&,
                                 const ResolvedType&)>
            match = [&](const ResolvedType& pat,
                        const ResolvedType& act) -> bool {
            if (pat.isGeneric) {
                const auto it = bound.find(pat.name);
                if (it == bound.end()) {
                    ResolvedType value = act;
                    // `Str`'s `ref` is intrinsic, not a borrow
                    // wrapper: bind `T = Str` exactly, as
                    // generic call inference does, or the
                    // specialized signature carries an owned
                    // `Str` no real argument matches.
                    if (!(value.name == "Str" &&
                          value.viewKind == "ref")) {
                        value.viewKind.clear();
                        value.viewScope.clear();
                    }
                    bound[pat.name] = value;
                    return true;
                }
                return sameType(it->second, act);
            }
            if (pat.params.size() != act.params.size()) {
                return false;
            }
            bool matched = true;
            for (size_t i = 0; i < pat.params.size(); ++i) {
                matched =
                    matched && match(pat.params[i], act.params[i]);
            }
            return matched;
        };
        ResolvedType actual = actualReceiver;
        if (!(actual.name == "Str" && actual.viewKind == "ref")) {
            actual.viewKind.clear();
            actual.viewScope.clear();
        }
        if (!match(*pattern, actual)) {
            return std::nullopt;
        }
        for (const auto& param : signature.typeParams) {
            if (!bound.contains(param)) {
                return std::nullopt;
            }
        }
        return bound;
    };

    // Generic free-function (and qualified) calls: the
    // recorded instantiation names the type arguments.
    for (const auto& [call, instantiation] :
         analysisResult.callInstantiations) {
        const Expr* callee = call->callee.get();
        const FunctionSignature* base =
            lookupCallableSignature(callee);
        if (!base || base->typeParams.empty()) {
            continue;
        }
        const FunctionSignature baseCopy = *base;
        const auto bindings = buildTypeBindings(
            baseCopy.typeParams, instantiation.typeArgs);
        if (bindings.size() != baseCopy.typeParams.size()) {
            continue;
        }
        if (const auto evaluated = specialize(
                baseCopy, bindings, instantiation.enclosingBounds)) {
            FunctionSignature specialized = baseCopy;
            specialized.setViewReturnSources(
                evaluated->sources, true);
            specialized.viewReturnStaticClaims =
                evaluated->staticClaims;
            specialized.viewReturnSourcePaths =
                evaluated->paramPaths;
            analysisResult.callFunctionSignatures[callee] =
                std::move(specialized);
        }
    }
    // Recorded concrete calls to an imported declaration
    // whose equation forwards to a dispatch this module
    // can resolve: evaluate with no type bindings.
    for (auto& [callee, signature] :
         analysisResult.callFunctionSignatures) {
        (void)callee;
        if (!signature.typeParams.empty()) {
            continue; // generic loop above owns these
        }
        if (const auto evaluated = specialize(signature, {})) {
            signature.setViewReturnSources(
                evaluated->sources, true);
            signature.viewReturnStaticClaims =
                evaluated->staticClaims;
            signature.viewReturnSourcePaths =
                evaluated->paramPaths;
        }
    }
    // Implementation methods (`Box[Holder].view`, and a
    // concrete imported method forwarding to a dispatch):
    // the recorded receiver type names the instantiation.
    for (auto& [callee, method] :
         analysisResult.callMethodSignatures) {
        (void)callee;
        if (!method.function.viewReturnSourceExpr.has_value()) {
            continue;
        }
        std::unordered_map<std::string, ResolvedType> bindings;
        if (!method.function.typeParams.empty()) {
            const auto derived = receiverBindings(
                method.function, method.receiverType);
            if (!derived.has_value()) {
                continue;
            }
            bindings = *derived;
        }
        if (const auto evaluated =
                specialize(method.function, bindings)) {
            method.function.setViewReturnSources(
                evaluated->sources, true);
            method.function.viewReturnStaticClaims =
                evaluated->staticClaims;
            method.function.viewReturnSourcePaths =
                evaluated->paramPaths;
        }
    }
    // Implementation operators (`box + other`).
    for (auto& [expr, signature] :
         analysisResult.callOperatorSignatures) {
        if (!signature.viewReturnSourceExpr.has_value()) {
            continue;
        }
        std::unordered_map<std::string, ResolvedType> bindings;
        if (!signature.typeParams.empty()) {
            const auto* binary =
                dynamic_cast<const BinaryExpr*>(expr);
            const ResolvedType* leftType =
                binary ? lookupExprType(binary->left.get()) : nullptr;
            if (!leftType) {
                continue;
            }
            const auto derived =
                receiverBindings(signature, *leftType);
            if (!derived.has_value()) {
                continue;
            }
            bindings = *derived;
        }
        if (const auto evaluated =
                specialize(signature, bindings)) {
            signature.setViewReturnSources(
                evaluated->sources, true);
            signature.viewReturnStaticClaims =
                evaluated->staticClaims;
            signature.viewReturnSourcePaths =
                evaluated->paramPaths;
        }
    }
}

bool SemanticAnalyzer::checkBorrowFromTemporary(
    const Expr* expr, const AstNode* node,
    const std::string& message, const AstNode* suppressNode) {
    if (!expr ||
        !expressionReturnsBorrowFromOwnedTemporary(*this, expr)) {
        return false;
    }
    // Defer every verdict: the may-set naming the temporary
    // may be the conservative bound-dispatch set, and only
    // per-instantiation specialization (after every body,
    // hence every implementation equation, is known) can
    // prove the temporary is not a source. The recheck
    // reports the identical CAT0114 when it still is one.
    pendingTemporaryBorrows.push_back(
        PendingTemporaryBorrow{expr, node, message, suppressNode});
    return true;
}

void SemanticAnalyzer::recheckPendingTemporaryBorrows() {
    for (const auto& pending : pendingTemporaryBorrows) {
        if (expressionReturnsBorrowFromOwnedTemporary(
                *this, pending.expr)) {
            reportError(pending.node, pending.message, "CAT0114");
        }
    }
    pendingTemporaryBorrows.clear();
}

void SemanticAnalyzer::updateViewSource(Symbol& sym, const Expr* value) {
    const auto next = resolveViewSources(value);
    if (conditionalDepth == 0) {
        sym.viewSources = next;
        return;
    }
    // The assignment may not execute: the carrier may still
    // hold its previous value, so sources union. An unknown
    // side makes the whole set unknown rather than claiming
    // the known side's parameters.
    if (!sym.viewSources.has_value() || !next.has_value()) {
        sym.viewSources.reset();
        return;
    }
    sym.viewSources =
        unionViewSources(std::move(*sym.viewSources), *next);
}

namespace {

// Recursive worker for isPlainCopyType. `visiting` holds the
// nominal types on the current path: a plain aggregate cannot
// contain itself without an owned indirection (Vec, Anchor,
// ...), which already answers false, so a revisit is a
// declaration cycle and answers false conservatively instead
// of recursing forever.
bool isPlainCopyTypeInner(
    const SemanticAnalyzer& sema, const ResolvedType& type,
    std::unordered_set<std::string>& visiting,
    std::unordered_map<std::string, bool>& memo, int& taints) {
    // Category is deliberately not consulted: carrier
    // adaptation stamps category View on a whole
    // `ref mut T` type, so a pointee peeled of its view
    // kind still carries View even when `T` is plain data.
    // Borrowed storage is recognised structurally instead:
    // a view kind or scope here, `Str`/`Span`/`Fn` and
    // view shapes answering false below, and any borrowed
    // part answering false recursively.
    if (!type.viewKind.empty() ||
        !type.scopeName.empty() || !type.viewScope.empty() ||
        type.isGeneric || type.isUnknown() ||
        type.isOpaqueExternal()) {
        return false;
    }
    // Plain scalars and plain handles: an Id[T] copies the
    // handle, never the payload, and ArenaError is a plain
    // tag, so neither borrows its parameter.
    if (isNumericTypeName(type.name) || type.name == "Bool" ||
        type.name == "Unit" || type.name == "ArenaError" ||
        type.name == "CStrError" ||
        type.name == "Id") {
        return true;
    }
    if (type.name == "Array") {
        return type.params.size() == 2 &&
            isPlainCopyTypeInner(sema, type.params.front(), visiting, memo, taints);
    }
    if (type.name == "Tuple" || type.name == "Maybe" ||
        type.name == "Result" || type.name == "Range") {
        return std::all_of(
            type.params.begin(), type.params.end(),
            [&](const ResolvedType& param) {
                return isPlainCopyTypeInner(sema, param, visiting, memo, taints);
            });
    }
    const std::string key = type.describeQualified();
    // Memoized per top-level query: a two-field generic
    // (`Pair[T] { a: T, b: T }` nested) reaches the same
    // subterm through both fields, and re-walking it per
    // field cost 2^depth. A result that depended on the
    // cycle/budget guard below is tainted and never memoized,
    // because the same type under a shallower stack could
    // answer differently.
    if (const auto found = memo.find(key); found != memo.end()) {
        return found->second;
    }
    const int taintsBefore = taints;
    // An expanding generic instantiation (`S[Vec[T]]` inside
    // `S[T]`) mints a new key per level; layout validation
    // names that cycle, and this walk stays bounded instead
    // of recursing on it first.
    if (visiting.size() >= 128 ||
        !visiting.insert(key).second) {
        ++taints;
        return false;
    }
    bool plain = false;
    if (const ShapeInfo* shape = sema.lookupShapeForType(type);
        shape && !shape->isViewShape) {
        const auto bindings =
            buildTypeBindings(shape->typeParams, type.params);
        plain = std::all_of(
            shape->fieldOrder.begin(), shape->fieldOrder.end(),
            [&](const std::string& field) {
                const auto it = shape->fields.find(field);
                return it != shape->fields.end() &&
                    isPlainCopyTypeInner(
                        sema, substituteType(it->second, bindings),
                        visiting, memo, taints);
            });
    } else if (const ChoiceInfo* choice =
                   sema.lookupChoiceForType(type)) {
        const auto bindings =
            buildTypeBindings(choice->typeParams, type.params);
        plain = true;
        for (const std::string& variant : choice->variantOrder) {
            const auto it = choice->variants.find(variant);
            if (it == choice->variants.end()) {
                plain = false;
                break;
            }
            for (const ResolvedType& payload : it->second.payloadTypes) {
                if (!isPlainCopyTypeInner(
                        sema, substituteType(payload, bindings),
                        visiting, memo, taints)) {
                    plain = false;
                    break;
                }
            }
            if (!plain) {
                break;
            }
        }
    }
    visiting.erase(key);
    if (taints == taintsBefore) {
        memo[key] = plain;
    }
    return plain;
}

} // namespace

bool SemanticAnalyzer::isPlainCopyType(const ResolvedType& type) const {
    std::unordered_set<std::string> visiting;
    std::unordered_map<std::string, bool> memo;
    int taints = 0;
    return isPlainCopyTypeInner(*this, type, visiting, memo, taints);
}

bool SemanticAnalyzer::canCopyOutPlain(
    const ResolvedType& from, const ResolvedType& to) const {
    if ((from.viewKind != "ref" && from.viewKind != "ref mut") ||
        !from.viewScope.empty() || !to.viewKind.empty() ||
        to.isView() || !to.scopeName.empty() ||
        !to.viewScope.empty()) {
        return false;
    }
    ResolvedType peeled = from;
    peeled.viewKind.clear();
    peeled.viewScope.clear();
    peeled.scopeName.clear();
    return sameType(peeled, to) && isPlainCopyType(to);
}

std::optional<ResolvedType> SemanticAnalyzer::refMutPointeeType(
    const ResolvedType& target) const {
    if (target.viewKind != "ref mut") {
        return std::nullopt;
    }
    ResolvedType pointee = target;
    pointee.viewKind.clear();
    pointee.viewScope.clear();
    if (!pointee.scopeName.empty() || pointee.name == "Str" ||
        pointee.name == "Span") {
        return std::nullopt;
    }
    if (const ShapeInfo* shape = lookupShapeForType(pointee);
        shape && shape->isViewShape) {
        return std::nullopt;
    }
    // A borrowed part (`Maybe[ref T]`, `Box[Str]`, a scoped
    // view payload) keeps its own view kind/category in the
    // parameter list, unlike the carrier adaptation stamped
    // on the whole type.
    if (pointee.name != "Fn" && pointee.name != "Id" &&
        std::any_of(
            pointee.params.begin(), pointee.params.end(),
            [](const ResolvedType& param) {
                return typeCarriesBorrow(param);
            })) {
        return std::nullopt;
    }
    if (!pointee.isUnknown() && !pointee.isOpaqueExternal()) {
        pointee.category = isPlainCopyType(pointee)
            ? TypeCategory::Plain
            : TypeCategory::Owned;
    }
    return pointee;
}

bool SemanticAnalyzer::isRefMutWriteThrough(
    const ResolvedType& target, const ResolvedType& value,
    bool explicitMutableBorrow) const {
    if (explicitMutableBorrow) {
        return false;
    }
    const auto pointee = refMutPointeeType(target);
    if (!pointee) {
        return false;
    }
    return canAssignType(value, *pointee) ||
        canCopyOutPlain(value, *pointee);
}

std::optional<ResolvedType> SemanticAnalyzer::declaredFieldType(
    const ResolvedType& objectType, const std::string& field) const {
    ResolvedType base = objectType;
    base.viewKind.clear();
    base.viewScope.clear();
    if (base.name == "Tuple") {
        const auto index = parseTupleProjectionIndex(field);
        if (index.has_value() && *index < base.params.size()) {
            return base.params[*index];
        }
        return std::nullopt;
    }
    const ShapeInfo* shape = lookupShapeForType(base);
    if (!shape) {
        return std::nullopt;
    }
    const auto it = shape->fields.find(field);
    if (it == shape->fields.end()) {
        return std::nullopt;
    }
    ResolvedType fieldType = substituteType(
        it->second, buildTypeBindings(shape->typeParams, base.params));
    if (shape->isViewShape) {
        fieldType = bindFormalScopeName(
            fieldType, shape->scopeParamName, base.scopeName);
    }
    return fieldType;
}

bool SemanticAnalyzer::canBorrowAsView(const ResolvedType& from, const ResolvedType& to) const {
    if (!to.isView()) {
        return false;
    }

    if (from.isOpaqueExternal() || to.isOpaqueExternal()) {
        return false;
    }

    if (from.isUnknown() || to.isUnknown()) {
        return true;
    }

    if (!(from.isOwned() || from.isView())) {
        return false;
    }

    // Nominal identity decides, not spelling: a value whose type
    // is spelled with the defining module's name borrows as the
    // import alias of the same declaration, and a same-spelled
    // type from another module does not.
    const bool sameNominal =
        !from.nominalIdentity.empty() && !to.nominalIdentity.empty()
            ? from.nominalIdentity == to.nominalIdentity
            : from.name == to.name;
    if (!sameNominal || from.params.size() != to.params.size()) {
        return false;
    }
    if (!to.scopeName.empty() && !from.scopeName.empty() && from.scopeName != to.scopeName) {
        return false;
    }

    for (size_t i = 0; i < from.params.size(); ++i) {
        if (!sameType(from.params[i], to.params[i])) {
            return false;
        }
    }

    if (!to.viewScope.empty()) {
        if (from.isView() && !from.viewScope.empty() && from.viewScope != to.viewScope) {
            return false;
        }
    } else if (from.isView() && !from.viewScope.empty()) {
        return to.viewKind == "ref";
    }

    if (from.isOwned()) {
        return true;
    }

    if (from.viewKind == to.viewKind) {
        return true;
    }

    return from.viewKind == "ref mut" && to.viewKind == "ref";
}

bool SemanticAnalyzer::canPassArgumentType(Expr* expr, const ResolvedType& from, const ResolvedType& to) const {
    if (from.isOpaqueExternal() || to.isOpaqueExternal()) {
        return false;
    }

    if (canAssignType(from, to) || canCopyOutPlain(from, to)) {
        return true;
    }

    if (from.isView() && !from.viewScope.empty() && to.isView() && to.viewScope.empty() && to.viewKind == "ref") {
        return true;
    }

    if (!to.isView() || !canBorrowAsView(from, to)) {
        return false;
    }

    if (to.viewKind != "ref mut") {
        return true;
    }

    if (from.isView()) {
        return from.viewKind == "ref mut";
    }

    return canBorrowExprAsRefMut(expr);
}

bool SemanticAnalyzer::canBorrowExprAsRefMut(const Expr* expr) const {
    if (!expr) {
        return false;
    }

    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        const auto sym = lookupSymbol(ident->name);
        if (!sym || sym->kind != SymbolKind::Variable) {
            return false;
        }
        if (sym->type.isView()) {
            return sym->type.viewKind == "ref mut";
        }
        // A `var` scalar is mutable storage just like a `var` shape:
        // `ref mut x` for `var x: Int32` and `ref mut m.value` for a
        // scalar field are the same borrow. A `var` Array[T, N] is
        // mutable storage too (replace and indexed stores write its
        // elements in place); tuple and range stay excluded.
        const bool plainScalar = sym->type.isPlain() &&
            (isNumericTypeName(sym->type.name) || sym->type.name == "Bool" ||
             sym->type.name == "Char");
        return sym->isMutable &&
            (sym->type.isOwned() || plainScalar || sym->type.name == "Array");
    }

    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        if (const auto* objectType = lookupExprType(member->object.get())) {
            if (objectType->isView()) {
                return objectType->viewKind == "ref mut";
            }
        }

        if (auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Variable && sym->isMutable && sym->type.isOwned()) {
                return true;
            }
        }

        return canBorrowExprAsRefMut(member->object.get());
    }

    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        if (const auto* objectType = lookupExprType(index->object.get())) {
            if (objectType->name == "Vec") {
                return false;
            }
            if (objectType->isView()) {
                return objectType->viewKind == "ref mut";
            }
        }

        if (auto* objectIdent = dynamic_cast<const IdentExpr*>(index->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Variable && sym->isMutable && sym->type.name == "Array") {
                return true;
            }
        }

        return canBorrowExprAsRefMut(index->object.get());
    }

    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return borrow->isMutable && canBorrowExprAsRefMut(borrow->target.get());
    }

    return false;
}

bool SemanticAnalyzer::isRawAddressType(const ResolvedType& type) const {
    return isRawAddressTypeName(type.name);
}

void SemanticAnalyzer::defineVariable(
    const std::string& name,
    const ResolvedType& type,
    bool isMutable,
    const std::string& duplicateMessage,
    const SourceSpan& duplicateSpan,
    std::optional<ViewSourceExpr> viewSources,
    BindingStmt* bindingDecl,
    std::string* backendBindingKeyOut,
    BindingOrigin origin) {
    auto sym = std::make_shared<Symbol>();
    sym->origin = origin;
    sym->name = name;
    sym->kind = SymbolKind::Variable;
    sym->isMutable = isMutable;
    sym->type = type;
    sym->bindingDecl = bindingDecl;
    sym->viewSources = std::move(viewSources);
    sym->declaredNamedScopes = activeNamedScopes;
    sym->lexicalDepth = lexicalScopeDepth;

    // Every local binding that reaches the backend gets a unique identity,
    // not only bindings shadowing a visible outer name: same-name bindings
    // in disjoint branches are distinct objects, and name-only identity
    // would collide in MIR/LIR consumers keyed by binding identity.
    if (bindingDecl != nullptr || backendBindingKeyOut != nullptr) {
        sym->backendBindingKey = "$local.binding." + std::to_string(nextLocalBindingIdentity++);
        if (bindingDecl != nullptr) {
            if (!bindingDecl->tuplePattern) {
                bindingDecl->backendBindingKey = sym->backendBindingKey;
            }
        }
    }

    if (backendBindingKeyOut != nullptr) {
        *backendBindingKeyOut = sym->backendBindingKey;
    }

    if (name == "_") {
        // `_` never binds a name (PRD): it discards the value, may be
        // repeated in one scope, and cannot be referred to. The backend
        // binding key above still identifies the discarded slot.
        return;
    }

    if (!scopes.define(name, sym)) {
        reportError(duplicateSpan,
                    duplicateMessage +
                        ". Hint: rename one of them; two bindings "
                        "with the same name cannot share one scope, "
                        "and the first binding stays in effect.",
                    "CAT0105");
    }
}

bool SemanticAnalyzer::isConditionLike(const ResolvedType& type) const {
    // Auto-deref: `if flag` over a `ref Bool` reads through.
    const ResolvedType derefed = autoDerefScalarType(type);
    return type.isUnknown() || (derefed.isPlain() && derefed.name == "Bool");
}

bool SemanticAnalyzer::blockDefinitelyTerminates(const BlockStmt* block) const {
    for (const auto& stmt : block->statements) {
        if (stmtDefinitelyTerminates(stmt.get())) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::stmtDefinitelyTerminates(const Stmt* stmt) const {
    if (dynamic_cast<const ReturnStmt*>(stmt) || dynamic_cast<const StopStmt*>(stmt) || dynamic_cast<const SkipStmt*>(stmt)) {
        return true;
    }

    if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
        const auto* valueType = binding->value ? lookupExprType(binding->value.get()) : nullptr;
        return valueType && valueType->name == "Never";
    }

    if (const auto* assignment = dynamic_cast<const AssignStmt*>(stmt)) {
        const auto* valueType = assignment->value ? lookupExprType(assignment->value.get()) : nullptr;
        return valueType && valueType->name == "Never";
    }

    if (auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        if (auto* ifExpr = dynamic_cast<const IfExpr*>(exprStmt->expr.get())) {
            return ifExpr->elseBlock && blockDefinitelyTerminates(ifExpr->thenBlock.get()) &&
                   blockDefinitelyTerminates(ifExpr->elseBlock.get());
        }
        if (auto* pickExpr = dynamic_cast<const PickExpr*>(exprStmt->expr.get())) {
            return !pickExpr->branches.empty() && std::all_of(
                pickExpr->branches.begin(),
                pickExpr->branches.end(),
                [&](const PickBranch& branch) { return blockDefinitelyTerminates(branch.body.get()); });
        }
        const auto* exprType = lookupExprType(exprStmt->expr.get());
        return exprType && exprType->name == "Never";
    }

    if (auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        return ifStmt->elseBlock && blockDefinitelyTerminates(ifStmt->thenBlock.get()) &&
               blockDefinitelyTerminates(ifStmt->elseBlock.get());
    }

    if (auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        if (pick->branches.empty()) {
            return false;
        }

        for (const auto& branch : pick->branches) {
            if (!blockDefinitelyTerminates(branch.body.get())) {
                return false;
            }
        }
        return true;
    }

    if (auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        return blockDefinitelyTerminates(raw->body.get());
    }

    if (auto* scopeStmt = dynamic_cast<const ScopeStmt*>(stmt)) {
        return blockDefinitelyTerminates(scopeStmt->body.get());
    }

    return false;
}

} // namespace claw::frontend
