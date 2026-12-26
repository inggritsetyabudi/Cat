#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>

// Nested static-claim summaries: see FnClaimSummary in
// types.h. The analysis is flow-insensitive inside a
// body (branch and loop states union, an unknown side
// poisons) and a least fixpoint over the module's
// declarations, so a maker returning a closure, a generic
// or parameter forwarder, and a field holding the closure
// all propagate the claim root to the call that finally
// claims it. Provenance that cannot be proven stays
// unknown and is never stamped by guessing.

namespace claw::frontend {

using namespace ownership_detail;

using Summary = FnClaimSummary;

struct ClaimEnv {
    // Name -> summary; nullopt is unknown provenance.
    std::unordered_map<std::string, std::optional<Summary>> values;
    // Name -> static roots a view binding is proven to
    // claim; nullopt is unknown.
    std::unordered_map<std::string,
                       std::optional<std::set<std::string>>>
        views;
};

namespace {

// True when merging a loop body changed an entry that
// existed before the loop. Only those entries can make a
// second iteration read a different summary than the
// first: a body-local binding is redefined by its own
// declaration every iteration, and reading it before that
// declaration is not a legal program. The loop two-pass
// below therefore re-runs only on a baseline change --
// unconditional re-running made nested loops exponential
// (2^depth; depth 24 hung `claw check`).
bool claimEnvBaselineChanged(const ClaimEnv& before,
                             const ClaimEnv& after) {
    for (const auto& [name, value] : before.values) {
        const auto found = after.values.find(name);
        if (found == after.values.end() || found->second != value) {
            return true;
        }
    }
    for (const auto& [name, value] : before.views) {
        const auto found = after.views.find(name);
        if (found == after.views.end() || found->second != value) {
            return true;
        }
    }
    return false;
}

void mergeEnvInto(ClaimEnv& target,
                  const ClaimEnv& source) {
    for (const auto& [name, value] : source.values) {
        const auto existing = target.values.find(name);
        if (existing == target.values.end()) {
            target.values[name] = value;
        } else if (!existing->second.has_value() ||
                   !value.has_value()) {
            existing->second = std::nullopt;
        } else {
            unionClaimSummary(*existing->second, *value);
        }
    }
    for (const auto& [name, value] : source.views) {
        const auto existing = target.views.find(name);
        if (existing == target.views.end()) {
            target.views[name] = value;
        } else if (!existing->second.has_value() ||
                   !value.has_value()) {
            existing->second = std::nullopt;
        } else {
            existing->second->insert(value->begin(), value->end());
        }
    }
}

const Expr* branchTail(const BlockStmt* block) {
    if (!block || block->statements.empty()) {
        return nullptr;
    }
    const auto* stmt =
        dynamic_cast<const ExprStmt*>(block->statements.back().get());
    return stmt ? stmt->expr.get() : nullptr;
}

ResolvedType stripClaimView(ResolvedType type) {
    if (!(type.name == "Str" && type.viewKind == "ref")) {
        type.viewKind.clear();
        type.viewScope.clear();
    }
    if (type.category == TypeCategory::View) {
        type.category = TypeCategory::Owned;
    }
    return type;
}

// Match a declaration pattern against an actual type,
// binding generic parameters. View wrappers on the
// actual are stripped unless the pattern is itself a
// view of a generic (`ref T` binds the referent).
bool matchClaimPattern(
    const ResolvedType& pattern, const ResolvedType& actual,
    std::unordered_map<std::string, ResolvedType>& bindings) {
    if (pattern.isGeneric) {
        const ResolvedType value = stripClaimView(actual);
        const auto found = bindings.find(pattern.name);
        if (found == bindings.end()) {
            bindings[pattern.name] = value;
            return true;
        }
        return sameType(found->second, value);
    }
    const ResolvedType patternBase = stripClaimView(pattern);
    const ResolvedType actualBase = stripClaimView(actual);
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
    if (patternBase.params.size() != actualBase.params.size()) {
        return false;
    }
    bool matched = true;
    for (size_t i = 0; i < patternBase.params.size(); ++i) {
        matched = matchClaimPattern(patternBase.params[i],
                                    actualBase.params[i],
                                    bindings) &&
            matched;
    }
    return matched;
}

// Keep only the claims at one call depth (a dispatch
// term selected at a single depth), rebasing a
// wildcard parameter dependency to that depth.
Summary filterClaimDepth(const Summary& source, size_t depth) {
    Summary result;
    result.unknown = source.unknown;
    for (const auto& [path, byDepth] : source.claims) {
        if (const auto found = byDepth.find(depth);
            found != byDepth.end()) {
            result.claims[path][depth] = found->second;
        }
    }
    for (const auto& [path, byDepth] : source.paramDeps) {
        std::set<std::tuple<std::string, size_t, int>> deps;
        if (const auto found = byDepth.find(depth);
            found != byDepth.end()) {
            deps.insert(found->second.begin(), found->second.end());
        }
        if (const auto found = byDepth.find(0);
            found != byDepth.end()) {
            deps.insert(found->second.begin(), found->second.end());
        }
        if (!deps.empty()) {
            result.paramDeps[path][depth] = deps;
        }
    }
    for (auto term : source.dispatches) {
        if (term.onlyDepth == 0 || term.onlyDepth == depth) {
            term.onlyDepth = depth;
            result.dispatches.push_back(std::move(term));
        }
    }
    return result;
}

std::set<std::string> rootsAtClaimDepth(const Summary& summary,
                                        size_t depth) {
    std::set<std::string> roots;
    if (const auto pathIt = summary.claims.find("");
        pathIt != summary.claims.end()) {
        if (const auto depthIt = pathIt->second.find(depth);
            depthIt != pathIt->second.end()) {
            roots = depthIt->second;
        }
    }
    return roots;
}

} // namespace

std::unordered_map<std::string, ResolvedType>
OwnershipChecker::claimCallTypeBindings(
    const CallExpr* call, const FunctionSignature* sig,
    const std::optional<MethodSignature>& methodSignature) const {
    std::unordered_map<std::string, ResolvedType> bindings;
    if (!call || !sig || sig->typeParams.empty()) {
        return bindings;
    }
    if (methodSignature.has_value() &&
        sig->receiverType.has_value()) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get())) {
            matchClaimPattern(*sig->receiverType,
                              typeOfExpr(member->object.get()),
                              bindings);
        }
    }
    for (size_t i = 0; i < sig->paramTypes.size() &&
                       i < call->args.size();
         ++i) {
        matchClaimPattern(sig->paramTypes[i],
                          typeOfExpr(call->args[i].get()), bindings);
    }
    // A parameter no argument pattern binds (an explicit
    // type argument only, `make_generic[Int32](1)` binds
    // through the value; a return-only parameter does
    // not) stays unbound: dispatch terms naming it stay
    // symbolic rather than guessed.
    return bindings;
}

// Resolve bound-dispatch terms to the one admitted
// implementation's summary. The overlap rule admits at
// most one implementation per receiver and contract;
// sema already proved the bound at the call site, so a
// unique signature whose contract and receiver pattern
// match is that implementation. Anything else with a
// concrete receiver is unproven and poisons.
Summary OwnershipChecker::resolveClaimDispatches(
    Summary summary, int depth) const {
    if (summary.dispatches.empty()) {
        return summary;
    }
    if (depth > 16 || !semantic) {
        return unknownClaimSummary();
    }
    Summary result;
    result.unknown = summary.unknown;
    result.claims = summary.claims;
    result.paramDeps = summary.paramDeps;
    for (auto term : summary.dispatches) {
        term.receiverType =
            substituteType(term.receiverType, claimTypeBindings);
        for (ResolvedType& arg : term.contractArgs) {
            arg = substituteType(arg, claimTypeBindings);
        }
        for (Summary& input : term.inputs) {
            input = substituteClaimSummaryTypes(
                std::move(input), claimTypeBindings);
        }
        if (term.receiverType.isGeneric ||
            term.receiverType.isUnknown()) {
            result.dispatches.push_back(std::move(term));
            continue;
        }
        const ResolvedType receiver =
            stripClaimView(term.receiverType);
        const std::string suffix = "." + term.methodName;
        std::map<std::string,
                 std::pair<const FunctionSignature*,
                           std::unordered_map<std::string,
                                              ResolvedType>>>
            matches;
        for (const auto& [key, signature] :
             semantic->result().functionsByName) {
            if (signature.identity.empty() ||
                key.size() <= suffix.size() ||
                key.compare(key.size() - suffix.size(),
                            suffix.size(), suffix) != 0 ||
                !signature.receiverType.has_value()) {
                continue;
            }
            const bool sameContract =
                !term.contractIdentity.empty() &&
                        !signature.contractIdentity.empty()
                    ? term.contractIdentity ==
                          signature.contractIdentity
                    : term.contractName == signature.contractName;
            if (!sameContract) {
                continue;
            }
            std::unordered_map<std::string, ResolvedType> bound;
            if (!matchClaimPattern(*signature.receiverType,
                                   receiver, bound)) {
                continue;
            }
            matches.emplace(signature.identity,
                            std::make_pair(&signature, bound));
        }
        if (matches.size() != 1) {
            return unknownClaimSummary();
        }
        const auto& [signature, bound] = matches.begin()->second;
        if (term.effect) {
            // The claim obtaining the dispatch result
            // makes, from the implementation's effects
            // (or its proven static-claim return when no
            // effect summary travels with it).
            Summary applied;
            bool proven = false;
            if (!signature->viewReturnStaticClaims.empty()) {
                applied.claims[""][1] =
                    signature->viewReturnStaticClaims;
                proven = true;
            }
            if (signature->claimEffects.has_value() &&
                !signature->claimEffects->unknown) {
                proven = true;
                for (const auto& [root, liveMax] :
                     signature->claimEffects->rootLiveMax) {
                    (void)liveMax;
                    applied.claims[""][1].insert(root);
                }
                for (const auto& [dep, liveMax] :
                     signature->claimEffects->paramLiveMax) {
                    (void)liveMax;
                    const auto& [path, input, delta] = dep;
                    if (input < term.inputs.size()) {
                        const Summary place = claimSummaryAtPath(
                            resolveClaimDispatches(
                                term.inputs[input], depth + 1),
                            path);
                        for (const std::string& root :
                             rootsAtClaimDepth(
                                 place,
                                 static_cast<size_t>(delta))) {
                            applied.claims[""][1].insert(root);
                        }
                        if (const auto pathIt =
                                place.paramDeps.find("");
                            pathIt != place.paramDeps.end()) {
                            for (const size_t depDepth :
                                 {size_t{0},
                                  static_cast<size_t>(delta)}) {
                                if (const auto found =
                                        pathIt->second.find(
                                            depDepth);
                                    found != pathIt->second.end()) {
                                    for (const auto& [innerPath,
                                                      inner,
                                                      innerDelta] :
                                         found->second) {
                                        applied.paramDeps[""][1]
                                            .insert(
                                                {innerPath, inner,
                                                 delta + innerDelta -
                                                     1});
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (!proven) {
                return unknownClaimSummary();
            }
            applied = resolveClaimDispatches(std::move(applied),
                                             depth + 1);
            if (term.onlyDepth > 0) {
                const long implDepth =
                    static_cast<long>(term.onlyDepth) -
                    term.depthDelta;
                if (implDepth < 1) {
                    continue;
                }
                applied = filterClaimDepth(
                    applied, static_cast<size_t>(implDepth));
            }
            if (term.depthDelta > 0) {
                for (int i = 0; i < term.depthDelta; ++i) {
                    applied = shiftedUpClaimSummary(applied);
                }
            } else {
                for (int i = 0; i < -term.depthDelta; ++i) {
                    applied = shiftedDownClaimSummary(applied);
                }
            }
            applied = claimSummaryAtPath(applied, term.resultPath);
            applied = prefixedClaimSummary(applied, term.path);
            unionClaimSummary(result, applied);
            continue;
        }
        std::optional<Summary> implSummary;
        if (const auto found =
                fnClaimSummaries.find(signature->identity);
            found != fnClaimSummaries.end()) {
            implSummary = found->second;
        } else if (signature->nestedClaimSummary.has_value()) {
            implSummary = signature->nestedClaimSummary;
        }
        if (!implSummary.has_value()) {
            return unknownClaimSummary();
        }
        Summary applied =
            applyClaimSummary(*implSummary, term.inputs, &bound);
        applied = resolveClaimDispatches(std::move(applied),
                                         depth + 1);
        if (term.onlyDepth > 0) {
            const long implDepth =
                static_cast<long>(term.onlyDepth) - term.depthDelta;
            if (implDepth < 1) {
                continue;
            }
            applied = filterClaimDepth(
                applied, static_cast<size_t>(implDepth));
        }
        if (term.depthDelta > 0) {
            for (int i = 0; i < term.depthDelta; ++i) {
                applied = shiftedUpClaimSummary(applied);
            }
        } else {
            for (int i = 0; i < -term.depthDelta; ++i) {
                applied = shiftedDownClaimSummary(applied);
            }
        }
        applied = claimSummaryAtPath(applied, term.resultPath);
        applied = prefixedClaimSummary(applied, term.path);
        unionClaimSummary(result, applied);
    }
    return result;
}

std::optional<Summary> OwnershipChecker::claimSummaryForSignature(
    const FunctionSignature* sig) const {
    if (!sig) {
        return std::nullopt;
    }
    if (const auto found = fnClaimSummaries.find(sig->identity);
        found != fnClaimSummaries.end()) {
        return found->second;
    }
    return sig->nestedClaimSummary;
}

std::vector<Summary> OwnershipChecker::claimCallInputs(
    const CallExpr* call,
    const std::optional<MethodSignature>& methodSignature,
    const ClaimEnv& env, size_t depth) const {
    std::vector<Summary> inputs;
    if (methodSignature.has_value()) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get())) {
            inputs.push_back(
                claimSummaryIn(member->object.get(), env, depth));
        }
    }
    for (const auto& arg : call->args) {
        inputs.push_back(claimSummaryIn(arg.get(), env, depth));
    }
    return inputs;
}

namespace {

// A bound dispatch with no proven implementation
// summary yet, as a summary term the instantiation
// resolves. Nullopt when the call is not a contract
// dispatch the summary can name.
std::optional<Summary> dispatchSummaryForCall(
    const CallExpr* call,
    const FunctionSignature* sig,
    const std::optional<MethodSignature>& methodSignature,
    const std::vector<Summary>& inputs,
    const ResolvedType& receiverType) {
    const auto* member =
        dynamic_cast<const MemberExpr*>(call->callee.get());
    if (!member || !methodSignature.has_value() ||
        (sig->contractIdentity.empty() &&
         sig->contractName.empty())) {
        return std::nullopt;
    }
    Summary summary;
    Summary::DispatchTerm term;
    term.contractName = sig->contractName;
    term.contractIdentity = sig->contractIdentity;
    term.methodName = member->member;
    term.receiverType = receiverType;
    term.inputs = inputs;
    summary.dispatches.push_back(std::move(term));
    return summary;
}

} // namespace

// The claim obtaining this value makes, at depth 1.
Summary OwnershipChecker::claimEventSummaryIn(
    const Expr* expr, const ClaimEnv& env, size_t depth) const {
    if (!expr || depth > 64) {
        return unknownClaimSummary();
    }
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        if (const auto found = env.views.find(ident->name);
            found != env.views.end()) {
            if (!found->second.has_value()) {
                return unknownClaimSummary();
            }
            Summary summary;
            if (!found->second->empty()) {
                summary.claims[""][1] = *found->second;
            }
            return summary;
        }
        return Summary{};
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(borrow->target.get());
            ident && staticPoolTypes.contains(ident->name) &&
            !env.values.contains(ident->name)) {
            Summary summary;
            summary.claims[""][1].insert(
                nominalTypeIdentity(moduleName, ident->name));
            return summary;
        }
        return claimEventSummaryIn(borrow->target.get(), env,
                                   depth + 1);
    }
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        Summary merged;
        for (const BlockStmt* branch :
             {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
            const Expr* tail = branchTail(branch);
            if (!tail) {
                return unknownClaimSummary();
            }
            unionClaimSummary(
                merged,
                claimEventSummaryIn(tail, env, depth + 1));
        }
        return merged;
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        if (pick->branches.empty()) {
            return unknownClaimSummary();
        }
        Summary merged;
        for (const PickBranch& branch : pick->branches) {
            const Expr* tail = branchTail(branch.body.get());
            if (!tail) {
                return unknownClaimSummary();
            }
            unionClaimSummary(
                merged,
                claimEventSummaryIn(tail, env, depth + 1));
        }
        return merged;
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get());
            member && member->member == "take") {
            if (const auto* ident = dynamic_cast<const IdentExpr*>(
                    member->object.get());
                ident && staticPoolTypes.contains(ident->name) &&
                !env.values.contains(ident->name)) {
                Summary summary;
                summary.claims[""][1].insert(
                    nominalTypeIdentity(moduleName, ident->name));
                return summary;
            }
        }
        const FunctionSignature* signature =
            resolveCallSignature(call->callee.get());
        const auto methodSignature =
            resolveMethodSignature(call->callee.get());
        const FunctionSignature* sig =
            methodSignature.has_value() ? &methodSignature->function
                                        : signature;
        if (sig) {
            Summary event;
            bool proven = false;
            if (!sig->viewReturnStaticClaims.empty()) {
                event.claims[""][1] = sig->viewReturnStaticClaims;
                proven = true;
            }
            if (sig->claimEffects.has_value() &&
                !sig->claimEffects->unknown) {
                proven = true;
                for (const auto& [root, liveMax] :
                     sig->claimEffects->rootLiveMax) {
                    (void)liveMax;
                    event.claims[""][1].insert(root);
                }
                for (const auto& [dep, liveMax] :
                     sig->claimEffects->paramLiveMax) {
                    (void)liveMax;
                    const auto& [path, input, delta] = dep;
                    event.paramDeps[""][1].insert(
                        {path, input, delta - 1});
                }
                const std::vector<Summary> inputs = claimCallInputs(
                    call, methodSignature, env, depth + 1);
                const auto bindings = claimCallTypeBindings(
                    call, sig, methodSignature);
                for (const auto& effect :
                     sig->claimEffects->dispatches) {
                    auto term = effect.term;
                    for (Summary& input : term.inputs) {
                        input = applyClaimSummary(input, inputs,
                                                  &bindings);
                    }
                    term.receiverType = substituteType(
                        term.receiverType, bindings);
                    for (ResolvedType& arg : term.contractArgs) {
                        arg = substituteType(arg, bindings);
                    }
                    term.path.clear();
                    term.onlyDepth = 1;
                    term.depthDelta =
                        1 - static_cast<int>(effect.depth);
                    event.dispatches.push_back(std::move(term));
                }
            }
            if (proven) {
                return event;
            }
            if (sig->viewReturnSourceProven &&
                sig->hasViewReturnSourceSummary()) {
                return Summary{};
            }
            // A local callee's claim effect is proven by
            // rechecking its body at the call site, not
            // by this summary; its return value claims
            // only what its equation names, handled above.
            if (fnDeclsByIdentity.contains(sig->identity)) {
                return Summary{};
            }
            return unknownClaimSummary();
        }
        // A closure call: the callee summary's depth-1
        // claims, dependencies, and dispatch terms are
        // exactly what this call claims.
        const Summary callee =
            claimSummaryIn(call->callee.get(), env, depth + 1);
        if (callee.unknown) {
            return unknownClaimSummary();
        }
        Summary event;
        const std::set<std::string> roots =
            rootsAtClaimDepth(callee, 1);
        if (!roots.empty()) {
            event.claims[""][1] = roots;
        }
        if (const auto pathIt = callee.paramDeps.find("");
            pathIt != callee.paramDeps.end()) {
            for (const size_t depDepth : {size_t{0}, size_t{1}}) {
                if (const auto found = pathIt->second.find(depDepth);
                    found != pathIt->second.end()) {
                    event.paramDeps[""][1].insert(
                        found->second.begin(), found->second.end());
                }
            }
        }
        for (auto term : callee.dispatches) {
            if (!term.path.empty() || !term.resultPath.empty()) {
                continue;
            }
            if (term.onlyDepth == 0 || term.onlyDepth == 1) {
                term.onlyDepth = 1;
                event.dispatches.push_back(std::move(term));
            }
        }
        return event;
    }
    if (dynamic_cast<const MemberExpr*>(expr) ||
        dynamic_cast<const IndexExpr*>(expr)) {
        const Summary place = claimSummaryIn(expr, env, depth + 1);
        if (place.unknown) {
            return unknownClaimSummary();
        }
        Summary event;
        const std::set<std::string> roots =
            rootsAtClaimDepth(place, 1);
        if (!roots.empty()) {
            event.claims[""][1] = roots;
        }
        return event;
    }
    if (dynamic_cast<const StringExpr*>(expr)) {
        return Summary{};
    }
    return unknownClaimSummary();
}

// Static roots a view-valued expression is proven to
// exclusively claim, or nullopt when unproven. This is
// the depth-1 claim of a closure returning the value.
std::optional<std::set<std::string>>
OwnershipChecker::viewClaimsIn(const Expr* expr,
                               const ClaimEnv& env,
                               size_t depth) const {
    const Summary event = claimEventSummaryIn(expr, env, depth);
    if (event.unknown) {
        return std::nullopt;
    }
    const Summary resolved = resolveClaimDispatches(event);
    if (resolved.unknown || !resolved.dispatches.empty()) {
        // A dispatch whose receiver is still generic, or
        // a parameter dependency, names no concrete root
        // yet: the claim is symbolic, not proven empty.
        const bool symbolic =
            !resolved.dispatches.empty() ||
            resolved.paramDeps.contains("");
        if (symbolic &&
            rootsAtClaimDepth(resolved, 1).empty()) {
            return std::nullopt;
        }
        if (resolved.unknown) {
            return std::nullopt;
        }
    }
    return rootsAtClaimDepth(resolved, 1);
}

// Summary of a value that may hold a closure (directly,
// in a field/element, or returned by a maker).
Summary OwnershipChecker::claimSummaryIn(const Expr* expr,
                                         const ClaimEnv& env,
                                         size_t depth) const {
    if (!expr || depth > 64) {
        return unknownClaimSummary();
    }
    const ResolvedType type = typeOfExpr(expr);
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        if (const auto found = env.values.find(ident->name);
            found != env.values.end()) {
            return found->second.has_value() ? *found->second
                                             : unknownClaimSummary();
        }
        if (!ident->backendBindingKey.empty()) {
            if (claimSummaryUnknownKeys.contains(
                    ident->backendBindingKey)) {
                return unknownClaimSummary();
            }
            if (const auto found = claimSummaryByKey.find(
                    ident->backendBindingKey);
                found != claimSummaryByKey.end()) {
                return found->second;
            }
        }
        if (const auto found = claimSummaryByName.find(ident->name);
            found != claimSummaryByName.end()) {
            return found->second;
        }
        // A named function is only called, never a value;
        // a plain owned value holds no closure claim.
        return typeContainsFnDeep(type) ? unknownClaimSummary()
                                        : Summary{};
    }
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        ClaimEnv bodyEnv = env;
        for (const ClosureParam& param : closure->params) {
            bodyEnv.values[param.name] = std::nullopt;
            bodyEnv.views[param.name] = std::nullopt;
        }
        std::vector<Summary> returns;
        if (closure->bodyExpr) {
            const ResolvedType resultType =
                typeOfExpr(closure->bodyExpr.get());
            if (typeContainsFnDeep(resultType) ||
                resultType.isGeneric) {
                returns.push_back(shiftedUpClaimSummary(claimSummaryIn(
                    closure->bodyExpr.get(), bodyEnv, depth + 1)));
            } else if (resultType.isView() ||
                       isBorrowCarrierType(resultType)) {
                returns.push_back(claimEventSummaryIn(
                    closure->bodyExpr.get(), bodyEnv, depth + 1));
            } else {
                returns.push_back(Summary{});
            }
        } else if (closure->bodyBlock) {
            claimEnvBlock(closure->bodyBlock.get(), bodyEnv,
                          returns, depth + 1, true);
        } else {
            return unknownClaimSummary();
        }
        if (returns.empty()) {
            return unknownClaimSummary();
        }
        Summary merged;
        for (const Summary& part : returns) {
            unionClaimSummary(merged, part);
        }
        return merged;
    }
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        // A recorded place summary (`holder.f` stored
        // through a field assignment) wins over deriving
        // from the root value.
        const Expr* root = expr;
        std::string path;
        while (const auto* inner =
                   dynamic_cast<const MemberExpr*>(root)) {
            path = "." + inner->member + path;
            root = inner->object.get();
        }
        if (const auto* rootIdent =
                dynamic_cast<const IdentExpr*>(root);
            rootIdent && !rootIdent->backendBindingKey.empty()) {
            const std::string key =
                rootIdent->backendBindingKey + "|" + path;
            if (claimSummaryUnknownKeys.contains(key)) {
                return unknownClaimSummary();
            }
            if (const auto found = claimSummaryByKey.find(key);
                found != claimSummaryByKey.end()) {
                return found->second;
            }
        }
        return claimSummaryAtPath(
            claimSummaryIn(member->object.get(), env, depth + 1),
            "." + member->member);
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return claimSummaryAtPath(
            claimSummaryIn(index->object.get(), env, depth + 1),
            "[]");
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return claimSummaryIn(borrow->target.get(), env, depth + 1);
    }
    if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        Summary merged;
        for (const ShapeInitField& field : shape->fields) {
            if (!field.value ||
                !typeContainsFnDeep(typeOfExpr(field.value.get()))) {
                continue;
            }
            unionClaimSummary(merged,
                      prefixedClaimSummary(claimSummaryIn(field.value.get(), env,
                                              depth + 1),
                               "." + field.name));
        }
        return merged;
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        Summary merged;
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            if (!typeContainsFnDeep(
                    typeOfExpr(tuple->elements[i].get()))) {
                continue;
            }
            unionClaimSummary(merged,
                      prefixedClaimSummary(claimSummaryIn(
                                   tuple->elements[i].get(), env,
                                   depth + 1),
                               "." + std::to_string(i)));
        }
        return merged;
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        Summary merged;
        for (const auto& element : array->elements) {
            if (!typeContainsFnDeep(typeOfExpr(element.get()))) {
                continue;
            }
            unionClaimSummary(merged,
                      prefixedClaimSummary(claimSummaryIn(element.get(), env,
                                              depth + 1),
                               "[]"));
        }
        return merged;
    }
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        Summary merged;
        for (const BlockStmt* branch :
             {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
            const Expr* tail = branchTail(branch);
            if (!tail) {
                return unknownClaimSummary();
            }
            unionClaimSummary(merged,
                      claimSummaryIn(tail, env, depth + 1));
        }
        return merged;
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        if (pick->branches.empty()) {
            return unknownClaimSummary();
        }
        Summary merged;
        for (const PickBranch& branch : pick->branches) {
            const Expr* tail = branchTail(branch.body.get());
            if (!tail) {
                return unknownClaimSummary();
            }
            unionClaimSummary(merged,
                      claimSummaryIn(tail, env, depth + 1));
        }
        return merged;
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // Carrier constructors pass the payload summary
        // through under the element path.
        if (semantic) {
            const auto ctor =
                semantic->result().choiceConstructors.find(expr);
            if (ctor != semantic->result().choiceConstructors.end() &&
                call->args.size() == 1 &&
                typeContainsFnDeep(
                    typeOfExpr(call->args.front().get()))) {
                return prefixedClaimSummary(
                    claimSummaryIn(call->args.front().get(), env,
                                   depth + 1),
                    "[]");
            }
        }
        const FunctionSignature* signature =
            resolveCallSignature(call->callee.get());
        const auto methodSignature =
            resolveMethodSignature(call->callee.get());
        const FunctionSignature* sig =
            methodSignature.has_value() ? &methodSignature->function
                                        : signature;
        if (sig) {
            const std::vector<Summary> inputs = claimCallInputs(
                call, methodSignature, env, depth + 1);
            const auto bindings =
                claimCallTypeBindings(call, sig, methodSignature);
            if (const auto summary =
                    claimSummaryForSignature(sig)) {
                return applyClaimSummary(*summary, inputs,
                                         &bindings);
            }
            // A bound dispatch (`x.make()` on a generic
            // receiver) names the contract, method, and
            // receiver pattern; the instantiation
            // resolves the one admitted implementation.
            if (const auto* member = dynamic_cast<const MemberExpr*>(
                    call->callee.get())) {
                if (const auto dispatch = dispatchSummaryForCall(
                        call, sig, methodSignature, inputs,
                        typeOfExpr(member->object.get()))) {
                    return substituteClaimSummaryTypes(
                        *dispatch, claimTypeBindings);
                }
            }
            // An imported maker without a summary, or a
            // builtin: unknown provenance, never guessed.
            return typeContainsFnDeep(type) || type.isGeneric
                ? unknownClaimSummary()
                : Summary{};
        }
        // Calling a closure value that returns a closure:
        // shift its summary down one depth.
        return shiftedDownClaimSummary(
            claimSummaryIn(call->callee.get(), env, depth + 1));
    }
    if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        const FunctionSignature* signature =
            resolveOperatorSignature(binary);
        if (signature) {
            if (const auto summary =
                    claimSummaryForSignature(signature)) {
                return applyClaimSummary(
                    *summary,
                    {claimSummaryIn(binary->left.get(), env,
                                    depth + 1),
                     claimSummaryIn(binary->right.get(), env,
                                    depth + 1)});
            }
        }
        return typeContainsFnDeep(type) ? unknownClaimSummary()
                                        : Summary{};
    }
    return typeContainsFnDeep(type) ? unknownClaimSummary() : Summary{};
}

Summary OwnershipChecker::claimSummaryOf(const Expr* expr) const {
    ClaimEnv env;
    return claimSummaryIn(expr, env, 0);
}

// Walk a body recording local summaries and collecting
// return summaries. Branch/loop states union into the
// enclosing environment (flow-insensitive): a binding
// that may hold either of two closures carries both
// claim roots, and an unknown side poisons it.
void OwnershipChecker::claimEnvBlock(
    const BlockStmt* block, ClaimEnv& env,
    std::vector<Summary>& returns, size_t depth,
    bool closureReturns) const {
    if (!block || depth > 64) {
        return;
    }
    const auto recordValue = [&](const std::string& name,
                                 const Expr* value) {
        if (!value) {
            env.values[name] = std::nullopt;
            env.views[name] = std::nullopt;
            return;
        }
        const ResolvedType valueType = typeOfExpr(value);
        if (typeContainsFnDeep(valueType) || valueType.isGeneric) {
            Summary summary = claimSummaryIn(value, env, depth + 1);
            const auto existing = env.values.find(name);
            if (existing != env.values.end() &&
                existing->second.has_value() && !summary.unknown) {
                unionClaimSummary(summary, *existing->second);
            }
            env.values[name] =
                summary.unknown
                    ? std::optional<Summary>(std::nullopt)
                    : std::optional<Summary>(std::move(summary));
        }
        if (valueType.isView() || isBorrowCarrierType(valueType)) {
            env.views[name] = viewClaimsIn(value, env, depth + 1);
        }
    };
    const auto recordReturn = [&](const Expr* value) {
        if (!value) {
            returns.push_back(Summary{});
            return;
        }
        const ResolvedType resultType = typeOfExpr(value);
        if (typeContainsFnDeep(resultType) || resultType.isGeneric) {
            Summary summary =
                claimSummaryIn(value, env, depth + 1);
            returns.push_back(closureReturns
                                  ? shiftedUpClaimSummary(summary)
                                  : summary);
        } else if (resultType.isView() ||
                   isBorrowCarrierType(resultType)) {
            // A function's view return claims ride the
            // signature's return equation, not this
            // summary; a closure returning the view
            // claims at depth 1 of its own summary.
            returns.push_back(closureReturns
                                  ? claimEventSummaryIn(
                                        value, env, depth + 1)
                                  : Summary{});
        } else {
            returns.push_back(Summary{});
        }
    };
    for (size_t i = 0; i < block->statements.size(); ++i) {
        const Stmt* stmt = block->statements[i].get();
        const bool last = i + 1 == block->statements.size();
        if (const auto* binding =
                dynamic_cast<const BindingStmt*>(stmt)) {
            recordValue(binding->name, binding->value.get());
        } else if (const auto* assign =
                       dynamic_cast<const AssignStmt*>(stmt)) {
            if (const auto* ident = dynamic_cast<const IdentExpr*>(
                    assign->target.get())) {
                recordValue(ident->name, assign->value.get());
            } else if (assign->value &&
                       typeContainsFnDeep(
                           typeOfExpr(assign->value.get()))) {
                // A field/element store updates the root
                // binding's place summary.
                const Expr* root = assign->target.get();
                std::string path;
                while (root) {
                    if (const auto* member =
                            dynamic_cast<const MemberExpr*>(root)) {
                        path = "." + member->member + path;
                        root = member->object.get();
                    } else if (const auto* index =
                                   dynamic_cast<const IndexExpr*>(
                                       root)) {
                        path = "[]" + path;
                        root = index->object.get();
                    } else {
                        break;
                    }
                }
                if (const auto* rootIdent =
                        dynamic_cast<const IdentExpr*>(root)) {
                    Summary stored = prefixedClaimSummary(
                        claimSummaryIn(assign->value.get(), env,
                                       depth + 1),
                        path);
                    const auto existing =
                        env.values.find(rootIdent->name);
                    if (existing != env.values.end() &&
                        existing->second.has_value()) {
                        unionClaimSummary(stored, *existing->second);
                    }
                    env.values[rootIdent->name] =
                        stored.unknown
                            ? std::optional<Summary>(std::nullopt)
                            : std::optional<Summary>(
                                  std::move(stored));
                }
            }
        } else if (const auto* ret =
                       dynamic_cast<const ReturnStmt*>(stmt)) {
            recordReturn(ret->value.get());
        } else if (const auto* exprStmt =
                       dynamic_cast<const ExprStmt*>(stmt)) {
            if (last && exprStmt->expr) {
                recordReturn(exprStmt->expr.get());
            }
        } else if (const auto* nested =
                       dynamic_cast<const BlockStmt*>(stmt)) {
            claimEnvBlock(nested, env, returns, depth + 1,
                          closureReturns);
        } else if (const auto* scope =
                       dynamic_cast<const ScopeStmt*>(stmt)) {
            claimEnvBlock(scope->body.get(), env, returns,
                          depth + 1, closureReturns);
        } else if (const auto* ifStmt =
                       dynamic_cast<const IfStmt*>(stmt)) {
            ClaimEnv thenEnv = env;
            claimEnvBlock(ifStmt->thenBlock.get(), thenEnv,
                          returns, depth + 1, closureReturns);
            mergeEnvInto(env, thenEnv);
            if (ifStmt->elseBlock) {
                ClaimEnv elseEnv = env;
                claimEnvBlock(ifStmt->elseBlock.get(), elseEnv,
                              returns, depth + 1, closureReturns);
                mergeEnvInto(env, elseEnv);
            }
        } else if (const auto* pickStmt =
                       dynamic_cast<const PickStmt*>(stmt)) {
            const Summary scrutinee = claimSummaryIn(
                pickStmt->value.get(), env, depth + 1);
            for (const PickBranch& branch : pickStmt->branches) {
                ClaimEnv branchEnv = env;
                for (const std::string& name : branch.bindings) {
                    Summary payload = claimSummaryAtPath(scrutinee, "[]");
                    branchEnv.values[name] =
                        payload.unknown
                            ? std::optional<Summary>(std::nullopt)
                            : std::optional<Summary>(
                                  std::move(payload));
                }
                claimEnvBlock(branch.body.get(), branchEnv,
                              returns, depth + 1, closureReturns);
                mergeEnvInto(env, branchEnv);
            }
        } else if (const auto* loop =
                       dynamic_cast<const LoopStmt*>(stmt)) {
            // Two passes: a binding assigned in the body
            // and read on the next iteration unions both.
            // The second pass runs only when the first
            // changed a pre-loop entry (see
            // claimEnvBaselineChanged); otherwise it would
            // recompute the identical summaries, and nested
            // loops multiply that work exponentially.
            const ClaimEnv beforeLoop = env;
            for (int pass = 0; pass < 2; ++pass) {
                ClaimEnv bodyEnv = env;
                claimEnvBlock(loop->body.get(), bodyEnv, returns,
                              depth + 1, closureReturns);
                mergeEnvInto(env, bodyEnv);
                if (!claimEnvBaselineChanged(beforeLoop, env)) {
                    break;
                }
            }
        } else if (const auto* scan =
                       dynamic_cast<const ScanStmt*>(stmt)) {
            ClaimEnv bodyEnv = env;
            Summary item = claimSummaryAtPath(
                claimSummaryIn(scan->iterable.get(), env,
                               depth + 1),
                "[]");
            bodyEnv.values[scan->itemName] =
                item.unknown
                    ? std::optional<Summary>(std::nullopt)
                    : std::optional<Summary>(std::move(item));
            claimEnvBlock(scan->body.get(), bodyEnv, returns,
                          depth + 1, closureReturns);
            mergeEnvInto(env, bodyEnv);
        } else if (const auto* tryStmt =
                       dynamic_cast<const TryStmt*>(stmt)) {
            recordValue(tryStmt->name, tryStmt->expr.get());
            if (tryStmt->failBlock) {
                ClaimEnv failEnv = env;
                claimEnvBlock(tryStmt->failBlock.get(), failEnv,
                              returns, depth + 1, closureReturns);
                mergeEnvInto(env, failEnv);
            }
        } else if (dynamic_cast<const RawStmt*>(stmt)) {
            returns.push_back(unknownClaimSummary());
        }
    }
}

// Least fixpoint over the module's declarations: each
// summary starts proven-empty and only grows (roots and
// dependencies union, unknown poisons), so recursion
// through a maker converges to the claims some base
// return reaches.
void OwnershipChecker::computeFnClaimSummaries(ModuleDecl* module) {
    fnClaimSummaries.clear();
    fnDeclsByIdentity.clear();
    fnMayClaim.clear();
    if (!module || !semantic) {
        return;
    }
    std::vector<FnDecl*> decls;
    for (auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<FnDecl*>(decl.get())) {
            decls.push_back(fn);
        } else if (auto* impl =
                       dynamic_cast<ImplementsDecl*>(decl.get())) {
            for (auto& method : impl->methods) {
                decls.push_back(method.get());
            }
        }
    }
    for (FnDecl* fn : decls) {
        const FunctionSignature* signature =
            semantic->lookupFunctionSignature(fn);
        if (signature && !signature->identity.empty()) {
            fnDeclsByIdentity[signature->identity] = fn;
            fnClaimSummaries[signature->identity] = Summary{};
        }
    }
    for (int pass = 0; pass < 32; ++pass) {
        bool changed = false;
        for (FnDecl* fn : decls) {
            const FunctionSignature* signature =
                semantic->lookupFunctionSignature(fn);
            if (!signature || signature->identity.empty() ||
                !fn->body) {
                continue;
            }
            ClaimEnv env;
            size_t inputIndex = 0;
            for (const FnParam& param : fn->params) {
                Summary symbolic;
                symbolic.paramDeps[""][0].insert(
                    {"", inputIndex, 0});
                env.values[param.name] = symbolic;
                env.views[param.name] = std::nullopt;
                ++inputIndex;
            }
            std::vector<Summary> returns;
            claimEnvBlock(fn->body.get(), env, returns, 0);
            Summary merged;
            for (const Summary& part : returns) {
                unionClaimSummary(merged, part);
            }
            Summary& stored = fnClaimSummaries[signature->identity];
            const Summary before = stored;
            unionClaimSummary(stored, merged);
            changed = changed || stored != before;
        }
        if (!changed) {
            break;
        }
    }
    // Which bodies may claim at all: a call whose
    // summary/effects name a claim, a dispatch, a
    // closure call of unknown or claiming provenance,
    // or a direct take. A generic instantiation or a
    // call under a live caller claim rechecks exactly
    // these bodies.
    for (FnDecl* fn : decls) {
        const FunctionSignature* signature =
            semantic->lookupFunctionSignature(fn);
        if (!signature || signature->identity.empty() ||
            !fn->body) {
            continue;
        }
        bool mayClaim = false;
        std::function<void(const BlockStmt*)> scanBlock;
        const std::function<void(const Expr*)> scanExpr =
            [&](const Expr* expr) {
            if (!expr || mayClaim) {
                return;
            }
            if (const auto* call =
                    dynamic_cast<const CallExpr*>(expr)) {
                if (const auto* member =
                        dynamic_cast<const MemberExpr*>(
                            call->callee.get());
                    member && member->member == "take") {
                    if (const auto* ident =
                            dynamic_cast<const IdentExpr*>(
                                member->object.get());
                        ident &&
                        staticPoolTypes.contains(ident->name)) {
                        mayClaim = true;
                        return;
                    }
                }
                const FunctionSignature* callSig =
                    resolveCallSignature(call->callee.get());
                const auto methodSig =
                    resolveMethodSignature(call->callee.get());
                const FunctionSignature* sig =
                    methodSig.has_value() ? &methodSig->function
                                          : callSig;
                if (sig) {
                    if (!sig->viewReturnStaticClaims.empty() ||
                        (sig->claimEffects.has_value() &&
                         sig->claimEffects->hasEffects())) {
                        mayClaim = true;
                        return;
                    }
                    if (const auto summary =
                            claimSummaryForSignature(sig);
                        summary.has_value() &&
                        summary->hasClaims()) {
                        mayClaim = true;
                        return;
                    }
                    if (!sig->contractIdentity.empty() ||
                        !sig->contractName.empty()) {
                        mayClaim = true;
                        return;
                    }
                } else {
                    const Summary callee =
                        claimSummaryOf(call->callee.get());
                    if (callee.unknown || callee.hasClaims() ||
                        !callee.paramDeps.empty()) {
                        mayClaim = true;
                        return;
                    }
                }
                scanExpr(call->callee.get());
                for (const auto& arg : call->args) {
                    scanExpr(arg.get());
                }
                return;
            }
            if (dynamic_cast<const ClosureExpr*>(expr)) {
                return; // claims when called, via its summary
            }
            if (const auto* binary =
                    dynamic_cast<const BinaryExpr*>(expr)) {
                scanExpr(binary->left.get());
                scanExpr(binary->right.get());
            } else if (const auto* unary =
                           dynamic_cast<const UnaryExpr*>(expr)) {
                scanExpr(unary->operand.get());
            } else if (const auto* member =
                           dynamic_cast<const MemberExpr*>(expr)) {
                scanExpr(member->object.get());
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(expr)) {
                scanExpr(index->object.get());
                scanExpr(index->index.get());
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(expr)) {
                scanExpr(borrow->target.get());
            } else if (const auto* tuple =
                           dynamic_cast<const TupleExpr*>(expr)) {
                for (const auto& element : tuple->elements) {
                    scanExpr(element.get());
                }
            } else if (const auto* array =
                           dynamic_cast<const ArrayExpr*>(expr)) {
                for (const auto& element : array->elements) {
                    scanExpr(element.get());
                }
            } else if (const auto* shape =
                           dynamic_cast<const ShapeInitExpr*>(expr)) {
                for (const auto& field : shape->fields) {
                    scanExpr(field.value.get());
                }
            } else if (const auto* fstring =
                           dynamic_cast<const FStringExpr*>(expr)) {
                for (const auto& part : fstring->parts) {
                    scanExpr(part.expr.get());
                }
            } else if (const auto* ifExpr =
                           dynamic_cast<const IfExpr*>(expr)) {
                scanExpr(ifExpr->condition.get());
                scanBlock(ifExpr->thenBlock.get());
                scanBlock(ifExpr->elseBlock.get());
            } else if (const auto* pick =
                           dynamic_cast<const PickExpr*>(expr)) {
                scanExpr(pick->value.get());
                for (const PickBranch& branch : pick->branches) {
                    scanBlock(branch.body.get());
                }
            }
        };
        scanBlock = [&](const BlockStmt* block) {
            if (!block || mayClaim) {
                return;
            }
            for (const auto& stmtPtr : block->statements) {
                const Stmt* stmt = stmtPtr.get();
                if (const auto* binding =
                        dynamic_cast<const BindingStmt*>(stmt)) {
                    scanExpr(binding->value.get());
                } else if (const auto* assign =
                               dynamic_cast<const AssignStmt*>(stmt)) {
                    scanExpr(assign->target.get());
                    scanExpr(assign->value.get());
                } else if (const auto* ret =
                               dynamic_cast<const ReturnStmt*>(stmt)) {
                    scanExpr(ret->value.get());
                } else if (const auto* exprStmt =
                               dynamic_cast<const ExprStmt*>(stmt)) {
                    scanExpr(exprStmt->expr.get());
                } else if (const auto* nested =
                               dynamic_cast<const BlockStmt*>(stmt)) {
                    scanBlock(nested);
                } else if (const auto* scope =
                               dynamic_cast<const ScopeStmt*>(stmt)) {
                    scanBlock(scope->body.get());
                } else if (const auto* ifStmt =
                               dynamic_cast<const IfStmt*>(stmt)) {
                    scanExpr(ifStmt->condition.get());
                    scanBlock(ifStmt->thenBlock.get());
                    scanBlock(ifStmt->elseBlock.get());
                } else if (const auto* loop =
                               dynamic_cast<const LoopStmt*>(stmt)) {
                    scanExpr(loop->condition.get());
                    scanBlock(loop->body.get());
                } else if (const auto* scan =
                               dynamic_cast<const ScanStmt*>(stmt)) {
                    scanExpr(scan->iterable.get());
                    scanBlock(scan->body.get());
                } else if (const auto* tryStmt =
                               dynamic_cast<const TryStmt*>(stmt)) {
                    scanExpr(tryStmt->expr.get());
                    scanBlock(tryStmt->failBlock.get());
                } else if (const auto* pick =
                               dynamic_cast<const PickStmt*>(stmt)) {
                    scanExpr(pick->value.get());
                    for (const PickBranch& branch : pick->branches) {
                        scanBlock(branch.body.get());
                    }
                }
                if (mayClaim) {
                    return;
                }
            }
        };
        scanBlock(fn->body.get());
        if (mayClaim) {
            fnMayClaim.insert(signature->identity);
        }
    }
}

// Record a binding/place summary from an adopted value:
// union across paths, unknown poisons and never
// downgrades, exactly as the literal-claim record did.
void OwnershipChecker::recordClaimSummary(
    const std::string& key, const std::string& name,
    const Summary& summary) {
    if (!name.empty()) {
        if (summary.unknown) {
            claimSummaryByName.erase(name);
        } else {
            Summary& stored = claimSummaryByName[name];
            unionClaimSummary(stored, summary);
        }
    }
    if (key.empty()) {
        return;
    }
    if (summary.unknown) {
        claimSummaryUnknownKeys.insert(key);
        claimSummaryByKey.erase(key);
        return;
    }
    if (!claimSummaryUnknownKeys.contains(key)) {
        Summary& stored = claimSummaryByKey[key];
        unionClaimSummary(stored, summary);
    }
    // Decompose place paths so `holder.f` resolves
    // directly from its place key.
    std::set<std::string> paths;
    for (const auto& [path, byDepth] : summary.claims) {
        (void)byDepth;
        if (!path.empty()) {
            paths.insert(path);
        }
    }
    for (const auto& [path, byDepth] : summary.paramDeps) {
        (void)byDepth;
        if (!path.empty()) {
            paths.insert(path);
        }
    }
    for (const std::string& path : paths) {
        const std::string placeKey = key + "|" + path;
        if (!claimSummaryUnknownKeys.contains(placeKey)) {
            Summary& stored = claimSummaryByKey[placeKey];
            unionClaimSummary(stored, claimSummaryAtPath(summary, path));
        }
    }
}

// A callee handed a proven claiming closure through a
// `fn` parameter (or a receiver field) is rechecked with
// that summary seeded on the parameter: two live claims
// through the parameter then conflict at `check` exactly
// as they do in the caller, instead of passing to panic
// at runtime. One claim, and a second claim after the
// first result's last use, stay legal in the recheck
// exactly as in the definition check -- the second still
// panics by the take-once contract, unchanged. Each
// distinct instantiation is rechecked once; the caller's
// checker state is restored whole, and only diagnostics
// survive.
void OwnershipChecker::maybeRecheckClaimInstantiation(
    CallExpr* call, const FunctionSignature* signature,
    const std::optional<MethodSignature>& methodSignature) {
    const FunctionSignature* sig =
        methodSignature.has_value() ? &methodSignature->function
                                    : signature;
    if (!sig || sig->identity.empty()) {
        return;
    }
    const auto declIt = fnDeclsByIdentity.find(sig->identity);
    if (declIt == fnDeclsByIdentity.end() || !declIt->second->body) {
        return;
    }
    FnDecl* callee = declIt->second;
    std::vector<const Expr*> inputs;
    if (methodSignature.has_value()) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get())) {
            inputs.push_back(member->object.get());
        }
    }
    for (const auto& arg : call->args) {
        inputs.push_back(arg.get());
    }
    std::unordered_map<std::string, Summary> seed;
    std::string key = sig->identity;
    bool anyClaims = false;
    for (size_t i = 0; i < inputs.size() && i < callee->params.size();
         ++i) {
        if (!typeContainsFnDeep(typeOfExpr(inputs[i]))) {
            continue;
        }
        const Summary summary =
            resolveClaimDispatches(claimSummaryOf(inputs[i]));
        if (summary.unknown || !summary.hasClaims()) {
            continue;
        }
        anyClaims = true;
        seed[callee->params[i].name] = summary;
        key += "|" + callee->params[i].name;
        for (const auto& [path, byDepth] : summary.claims) {
            for (const auto& [depth, roots] : byDepth) {
                for (const std::string& root : roots) {
                    key += "|" + path + ":" +
                        std::to_string(depth) + ":" + root;
                }
            }
        }
    }
    // A generic instantiation of a body that may claim
    // through a bound dispatch, and any call of a body
    // that may claim while the caller holds a claim
    // live, recheck with those facts seeded: the
    // definition check alone cannot see either.
    const auto bindings =
        claimCallTypeBindings(call, sig, methodSignature);
    bool concreteBindings = !sig->typeParams.empty();
    for (const std::string& param : sig->typeParams) {
        const auto found = bindings.find(param);
        if (found == bindings.end() || found->second.isGeneric ||
            found->second.isUnknown()) {
            concreteBindings = false;
        } else {
            key += "|T:" + param + "=" +
                found->second.describeQualified();
        }
    }
    std::set<std::string> liveRoots;
    for (const auto& [name, state] : varStates) {
        (void)name;
        for (const BorrowToken& token : state.activeBorrows) {
            const std::string prefix = "static:";
            if (token.rootBindingIdentity.rfind(prefix, 0) == 0) {
                liveRoots.insert(
                    token.rootBindingIdentity.substr(prefix.size()));
            }
        }
    }
    for (const std::string& root : liveRoots) {
        key += "|live:" + root;
    }
    const bool mayClaim = fnMayClaim.contains(sig->identity);
    const bool worthRecheck = anyClaims ||
        (mayClaim && concreteBindings) ||
        (mayClaim && !liveRoots.empty());
    if (!worthRecheck || claimRecheckVisited.contains(key) ||
        claimRecheckVisited.size() >= 256) {
        return;
    }
    claimRecheckVisited.insert(key);

    const auto savedVarStates = varStates;
    const bool savedReachable = pathReachable;
    const auto savedScopes = scopeStack;
    const auto savedResult = ownershipResult;
    const auto savedProvenance = borrowProvenance;
    const auto savedTransient = transientCarrierTokens;
    const auto savedLastUse = lastUseByName;
    const auto savedMentioned = closureMentionedNames;
    const auto savedEscaping = escapingUseNames;
    const auto savedLoopCondition = loopConditionUseNames;
    const auto savedEvents = carrierEventsByName;
    const auto savedExits = carrierExits;
    const auto savedContexts = carrierContexts;
    const auto savedAltGroups = carrierAltGroups;
    const auto savedStmtSequence = stmtSequence;
    const auto savedStmtContext = stmtContext;
    const auto savedPending = pendingClosureCaptureFrames;
    const auto savedEnded = endedCaptureSourceIds;
    const auto savedOrphaned = orphanedCaptureTokens;
    const auto savedByName = claimSummaryByName;
    const auto savedByKey = claimSummaryByKey;
    const auto savedUnknownKeys = claimSummaryUnknownKeys;
    const auto savedReturnClaims = closureReturnClaimsByKey;
    const auto savedReturnUnknown = closureReturnClaimUnknownKeys;
    const auto savedEnvKnowledge = closureEnvKnowledgeByKey;
    const auto savedLoopEdges = loopEdgeStack;
    const size_t savedLoopDepth = loopDepth;
    const size_t savedDeadDepth = deadBranchDepth;
    const auto savedTypeBindings = claimTypeBindings;

    pendingParamClaimSeed = seed;
    pendingTypeBindingSeed = bindings;
    pendingLiveClaimRoots = liveRoots;
    checkFnDecl(callee);

    varStates = savedVarStates;
    pathReachable = savedReachable;
    scopeStack = savedScopes;
    ownershipResult = savedResult;
    borrowProvenance = savedProvenance;
    transientCarrierTokens = savedTransient;
    lastUseByName = savedLastUse;
    closureMentionedNames = savedMentioned;
    escapingUseNames = savedEscaping;
    loopConditionUseNames = savedLoopCondition;
    carrierEventsByName = savedEvents;
    carrierExits = savedExits;
    carrierContexts = savedContexts;
    carrierAltGroups = savedAltGroups;
    stmtSequence = savedStmtSequence;
    stmtContext = savedStmtContext;
    pendingClosureCaptureFrames = savedPending;
    endedCaptureSourceIds = savedEnded;
    orphanedCaptureTokens = savedOrphaned;
    claimSummaryByName = savedByName;
    claimSummaryByKey = savedByKey;
    claimSummaryUnknownKeys = savedUnknownKeys;
    closureReturnClaimsByKey = savedReturnClaims;
    closureReturnClaimUnknownKeys = savedReturnUnknown;
    closureEnvKnowledgeByKey = savedEnvKnowledge;
    loopEdgeStack = savedLoopEdges;
    loopDepth = savedLoopDepth;
    deadBranchDepth = savedDeadDepth;
    claimTypeBindings = savedTypeBindings;
}

// An imported callee's claim effects: its body cannot
// be rechecked here, so the export summary's maximum
// simultaneously live claims decide. Two live claims of
// one root inside the callee, or one claim while the
// caller holds that root live, is the same CAT0202 a
// second live claim in this module reports.
void OwnershipChecker::checkClaimEffects(
    CallExpr* call, const FunctionSignature* signature,
    const std::optional<MethodSignature>& methodSignature) {
    const FunctionSignature* sig =
        methodSignature.has_value() ? &methodSignature->function
                                    : signature;
    if (!sig || !sig->claimEffects.has_value() ||
        sig->claimEffects->unknown ||
        fnDeclsByIdentity.contains(sig->identity)) {
        return;
    }
    const ClaimEffectSummary& effects = *sig->claimEffects;
    if (!effects.hasEffects()) {
        return;
    }
    ClaimEnv env;
    const std::vector<Summary> inputs =
        claimCallInputs(call, methodSignature, env, 0);
    const auto bindings =
        claimCallTypeBindings(call, sig, methodSignature);
    std::map<std::string, size_t> liveMax = effects.rootLiveMax;
    const auto addRoot = [&](const std::string& root,
                             size_t count) {
        size_t& stored = liveMax[root];
        stored = std::max(stored, count);
    };
    for (const auto& [dep, count] : effects.paramLiveMax) {
        const auto& [path, input, delta] = dep;
        if (input >= inputs.size() || delta < 1) {
            continue;
        }
        const Summary actual =
            resolveClaimDispatches(inputs[input]);
        if (actual.unknown) {
            continue;
        }
        const Summary place = claimSummaryAtPath(actual, path);
        for (const std::string& root : rootsAtClaimDepth(
                 place, static_cast<size_t>(delta))) {
            addRoot(root, count);
        }
    }
    for (const auto& effect : effects.dispatches) {
        Summary summary;
        auto term = effect.term;
        for (Summary& input : term.inputs) {
            input = applyClaimSummary(input, inputs, &bindings);
        }
        term.receiverType =
            substituteType(term.receiverType, bindings);
        for (ResolvedType& arg : term.contractArgs) {
            arg = substituteType(arg, bindings);
        }
        summary.dispatches.push_back(std::move(term));
        const Summary resolved = resolveClaimDispatches(summary);
        if (resolved.unknown) {
            continue;
        }
        const Summary place = claimSummaryAtPath(
            resolved, effect.term.path);
        for (const std::string& root :
             rootsAtClaimDepth(place, effect.depth)) {
            addRoot(root, effect.liveMax);
        }
    }
    std::set<std::string> liveRoots;
    for (const auto& [name, state] : varStates) {
        (void)name;
        for (const BorrowToken& token : state.activeBorrows) {
            const std::string prefix = "static:";
            if (token.rootBindingIdentity.rfind(prefix, 0) == 0) {
                liveRoots.insert(
                    token.rootBindingIdentity.substr(prefix.size()));
            }
        }
    }
    for (const auto& [root, count] : liveMax) {
        if (count >= 2 ||
            (count >= 1 && liveRoots.contains(root))) {
            BorrowToken token;
            token.rootName = root;
            token.viewKind = "ref mut";
            token.rootBindingIdentity = "static:" + root;
            reportError(call, borrowConflictMessage(token, token));
        }
    }
}

} // namespace claw::frontend
