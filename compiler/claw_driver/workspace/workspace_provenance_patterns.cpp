#include "claw_driver/workspace/workspace_borrow_provenance_internal.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <limits>
#include <set>
#include <unordered_set>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;

namespace workspace_detail {


// Syntactic type pattern of a written type, in the
// current frame: generic parameters stay generic, a
// nominal name carries its identity, `Self` is the
// receiver pattern.
std::optional<ResolvedType> BodyProvenance::patternOf(const TypeNode* node) const {
    if (!node) {
        return std::nullopt;
    }
    const Frame& frame = currentFrame();
    if (node->name == "Self" && frame.selfPattern.has_value()) {
        ResolvedType pattern = *frame.selfPattern;
        if (!node->viewKind.empty()) {
            pattern.viewKind = node->viewKind;
            pattern.category = TypeCategory::View;
        }
        return pattern;
    }
    ResolvedType pattern;
    // A plain `fn` type node carries no name: spell
    // the pattern `Fn` so a call through a `fn`
    // parameter infers its return pattern (the last
    // param) and a claimed handle binding keeps its
    // container type for builtin extraction.
    pattern.name = node->isFnType
        ? "Fn"
        : node->isTuple ? "Tuple"
                        : canonicalHead(node->name);
    pattern.isGeneric =
        std::find(frame.typeParams.begin(),
                  frame.typeParams.end(),
                  node->name) != frame.typeParams.end();
    const auto identity = context.typeIdentities.find(node->name);
    if (identity != context.typeIdentities.end() &&
        !pattern.isGeneric) {
        pattern.nominalIdentity = identity->second;
    }
    pattern.viewKind = node->viewKind;
    pattern.scopeName = node->scopeName;
    pattern.viewScope = node->viewScope;
    pattern.category = !node->viewKind.empty()
        ? TypeCategory::View
        : TypeCategory::Owned;
    for (const auto& param : node->params) {
        if (const auto inner = patternOf(param.get())) {
            pattern.params.push_back(*inner);
        }
    }
    if (node->isFnType && node->fnReturnType) {
        if (const auto inner = patternOf(node->fnReturnType.get())) {
            pattern.params.push_back(*inner);
        }
    }
    return pattern;
}


bool BodyProvenance::matchPattern(
    const ResolvedType& pattern, const ResolvedType& actual,
    std::unordered_map<std::string, ResolvedType>& bound) {
    if (pattern.isGeneric) {
        const auto it = bound.find(pattern.name);
        if (it == bound.end()) {
            bound[pattern.name] = stripPatternView(actual);
            return true;
        }
        return sameType(it->second, stripPatternView(actual));
    }
    const ResolvedType patternBase = stripPatternView(pattern);
    const ResolvedType actualBase = stripPatternView(actual);
    if (!patternBase.nominalIdentity.empty() &&
        !actualBase.nominalIdentity.empty()) {
        if (patternBase.nominalIdentity !=
            actualBase.nominalIdentity) {
            return false;
        }
    } else if (canonicalHead(patternBase.name) !=
               canonicalHead(actualBase.name)) {
        return false;
    }
    if (patternBase.params.size() != actualBase.params.size()) {
        return false;
    }
    for (size_t i = 0; i < patternBase.params.size(); ++i) {
        if (!matchPattern(patternBase.params[i],
                          actualBase.params[i], bound)) {
            return false;
        }
    }
    return true;
}


// Type arguments of a generic callee at this call:
// explicit arguments first, else inferred by matching
// parameter patterns (and the receiver pattern) against
// the actual argument patterns. Empty when any
// parameter stays unbound; evaluation then keeps the
// term's conservative set.
std::vector<ResolvedType> BodyProvenance::inferTypeArgs(
    const std::vector<std::string>& typeParams,
    const std::optional<ResolvedType>& receiverPattern,
    const std::optional<ResolvedType>& actualReceiver,
    const std::vector<ResolvedType>& paramPatterns,
    const std::vector<std::optional<ResolvedType>>& argPatterns,
    const std::vector<std::unique_ptr<TypeNode>>* explicitArgs)
    const {
    std::vector<ResolvedType> typeArgs;
    if (typeParams.empty()) {
        return typeArgs;
    }
    if (explicitArgs && explicitArgs->size() == typeParams.size()) {
        for (const auto& arg : *explicitArgs) {
            const auto pattern = patternOf(arg.get());
            if (!pattern.has_value()) {
                return {};
            }
            typeArgs.push_back(stripPatternView(*pattern));
        }
        return typeArgs;
    }
    std::unordered_map<std::string, ResolvedType> bound;
    if (receiverPattern.has_value() &&
        actualReceiver.has_value()) {
        matchPattern(*receiverPattern, *actualReceiver, bound);
    }
    for (size_t i = 0;
         i < paramPatterns.size() && i < argPatterns.size();
         ++i) {
        if (argPatterns[i].has_value()) {
            matchPattern(paramPatterns[i], *argPatterns[i], bound);
        }
    }
    for (const auto& param : typeParams) {
        const auto it = bound.find(param);
        if (it == bound.end()) {
            return {};
        }
        typeArgs.push_back(it->second);
    }
    return typeArgs;
}


Provenance BodyProvenance::siblingTerm(
    const BorrowSibling& sibling, bool isMethod,
    const Provenance& receiver,
    const std::vector<Provenance>& args,
    const std::optional<ResolvedType>& actualReceiver,
    const std::vector<std::optional<ResolvedType>>& argPatterns,
    const std::vector<std::unique_ptr<TypeNode>>* explicitArgs) {
    const ProveResult proven = proveSibling(sibling);
    ViewSourceExpr::CallTerm term;
    term.calleeIdentity = sibling.identity;
    term.hasFixedSources = true;
    if (proven.sources.has_value() &&
        !visiting.contains(sibling.fn)) {
        term.fixedSources.assign(proven.sources->begin(),
                                 proven.sources->end());
    } else {
        term.fixedSources = conservativeSources(
            isMethod, sibling.receiverPattern,
            sibling.paramPatterns);
    }
    term.calleeTypeArgs = inferTypeArgs(
        sibling.typeParams, sibling.receiverPattern,
        actualReceiver, sibling.paramPatterns, argPatterns,
        explicitArgs);
    std::vector<Provenance> inputs;
    if (isMethod) {
        inputs.push_back(receiver);
    }
    inputs.insert(inputs.end(), args.begin(), args.end());
    const auto bindings = buildTypeBindings(
        sibling.typeParams, term.calleeTypeArgs);
    Provenance result = termProvenance(
        std::move(term), inputs, proven.staticClaims);
    std::vector<FnClaimSummary> inputSummaries;
    for (const Provenance& input : inputs) {
        inputSummaries.push_back(input.claim);
    }
    result.claim = applyClaimSummary(
        siblingClaimSummary(sibling), inputSummaries,
        &bindings);
    eventFromEffects(siblingClaimEffects(sibling), inputs,
                     bindings, result);
    for (const std::string& root : proven.staticClaims) {
        result.event.claims[""][1].insert(root);
        EffectKey key;
        key.kind = EffectKey::Kind::Root;
        key.root = root;
        addEventCount(result, key, 1);
    }
    return result;
}


Provenance BodyProvenance::importedTerm(
    const FunctionSignature& signature, bool isMethod,
    const Provenance& receiver,
    const std::vector<Provenance>& args,
    const std::optional<ResolvedType>& actualReceiver,
    const std::vector<std::optional<ResolvedType>>& argPatterns,
    const std::vector<std::unique_ptr<TypeNode>>* explicitArgs) {
    ViewSourceExpr::CallTerm term;
    term.calleeIdentity = signature.identity;
    term.hasFixedSources = true;
    if (signature.hasViewReturnSourceSummary()) {
        const auto sources = signature.viewReturnSources();
        term.fixedSources.assign(sources.begin(), sources.end());
    } else {
        term.fixedSources = conservativeSources(
            isMethod, signature.receiverType,
            signature.paramTypes);
    }
    term.calleeTypeArgs = inferTypeArgs(
        signature.typeParams, signature.receiverType,
        actualReceiver, signature.paramTypes, argPatterns,
        explicitArgs);
    std::vector<Provenance> inputs;
    if (isMethod) {
        inputs.push_back(receiver);
    }
    inputs.insert(inputs.end(), args.begin(), args.end());
    const auto bindings = buildTypeBindings(
        signature.typeParams, term.calleeTypeArgs);
    Provenance result = termProvenance(
        std::move(term), inputs,
        signature.viewReturnStaticClaims);
    std::vector<FnClaimSummary> inputSummaries;
    for (const Provenance& input : inputs) {
        inputSummaries.push_back(input.claim);
    }
    if (signature.nestedClaimSummary.has_value()) {
        result.claim = applyClaimSummary(
            *signature.nestedClaimSummary, inputSummaries,
            &bindings);
    } else if (patternMayHoldFn(signature.returnType)) {
        result.claim = unknownClaimSummary();
    }
    if (signature.claimEffects.has_value()) {
        eventFromEffects(*signature.claimEffects, inputs,
                         bindings, result);
    } else if (patternCarriesBorrow(signature.returnType) ||
               patternMayHoldFn(signature.returnType)) {
        result.event = unknownClaimSummary();
    }
    for (const std::string& root :
         signature.viewReturnStaticClaims) {
        result.event.claims[""][1].insert(root);
        EffectKey key;
        key.kind = EffectKey::Kind::Root;
        key.root = root;
        addEventCount(result, key, 1);
    }
    return result;
}


// Bound dispatch term: the contract identity and
// arguments from the bound that provided the method,
// the receiver pattern as written in this frame. The
// collapsed set is the contract's conservative set;
// only the importer's resolution to the one admitted
// implementation may narrow it.
Provenance BodyProvenance::dispatchTerm(
    const BoundInfo& bound, const BorrowContract& contract,
    const std::string& methodName,
    const ResolvedType& receiverPattern,
    const Provenance& receiver,
    const std::vector<Provenance>& args) {
    const auto methodIt = contract.methods.find(methodName);
    const bool hasSelf = methodIt != contract.methods.end() &&
        methodIt->second.hasSelf;
    ViewSourceExpr::CallTerm term;
    term.isContractDispatch = true;
    term.contractName = bound.contract;
    term.contractIdentity = bound.contractIdentity.empty()
        ? contract.identity
        : bound.contractIdentity;
    term.methodName = methodName;
    term.receiverType = stripPatternView(receiverPattern);
    term.contractArgs = bound.contractArgs;
    term.hasFixedSources = true;
    term.fixedSources = conservativeSources(
        hasSelf, receiverPattern,
        methodIt != contract.methods.end()
            ? methodIt->second.paramPatterns
            : std::vector<ResolvedType>{});
    std::vector<Provenance> inputs;
    if (hasSelf) {
        inputs.push_back(receiver);
    }
    inputs.insert(inputs.end(), args.begin(), args.end());
    Provenance result =
        termProvenance(std::move(term), inputs);
    FnClaimSummary::DispatchTerm claimTerm;
    claimTerm.contractName = bound.contract;
    claimTerm.contractIdentity = bound.contractIdentity.empty()
        ? contract.identity
        : bound.contractIdentity;
    claimTerm.methodName = methodName;
    claimTerm.receiverType = stripPatternView(receiverPattern);
    claimTerm.contractArgs = bound.contractArgs;
    for (const Provenance& input : inputs) {
        claimTerm.inputs.push_back(input.claim);
    }
    result.claim.dispatches.push_back(claimTerm);
    // A dispatch may claim through the
    // implementation whatever it returns: a
    // scalar-returning claimer claims exactly as a
    // view-returning one does, so the immediate
    // dispatch effect is recorded unconditionally
    // for the instantiation to resolve.
    if (methodIt != contract.methods.end()) {
        auto effectTerm = claimTerm;
        effectTerm.onlyDepth = 1;
        effectTerm.effect = true;
        result.event.dispatches.push_back(effectTerm);
        EffectKey key;
        key.kind = EffectKey::Kind::Dispatch;
        key.dispatch.term = effectTerm;
        key.dispatch.depth = 1;
        key.dispatch.liveMax = 1;
        addEventCount(result, key, 1);
    }
    return result;
}


// The bound providing `methodName` on generic receiver
// `param`, first match in declaration order, mirroring
// semantic analysis so the term names the same contract
// instantiation the body was checked against.
const BoundInfo* BodyProvenance::boundProviding(const std::string& param,
                                const std::string& methodName,
                                const BorrowContract*& contract)
    const {
    contract = nullptr;
    for (const auto& bound : currentFrame().bounds) {
        if (bound.param != param) {
            continue;
        }
        const auto contractIt = context.contracts.find(bound.contract);
        if (contractIt == context.contracts.end() ||
            !contractIt->second.methods.contains(methodName)) {
            continue;
        }
        contract = &contractIt->second;
        return &bound;
    }
    return nullptr;
}


bool BodyProvenance::siblingHasSelf(const BorrowSibling& sibling) {
    return !sibling.fn->params.empty() &&
           sibling.fn->params.front().isSelf;
}


// Maps a sibling callable's proven collapsed may-set
// back into this body's provenance (the multi-sibling
// fallback, where no single identity can be named).
Provenance BodyProvenance::mapSiblingSource(
    const BorrowSibling& sibling, bool isMethod,
    const Provenance& receiver,
    const std::vector<Provenance>& args) {
    const ProveResult proven = proveSibling(sibling);
    Provenance joined;
    joined.exprKnown = false;
    joined.staticClaims = proven.staticClaims;
    {
        std::vector<Provenance> inputs;
        if (isMethod) {
            inputs.push_back(receiver);
        }
        inputs.insert(inputs.end(), args.begin(), args.end());
        std::vector<FnClaimSummary> inputSummaries;
        for (const Provenance& input : inputs) {
            inputSummaries.push_back(input.claim);
        }
        joined.claim = applyClaimSummary(
            siblingClaimSummary(sibling), inputSummaries);
        eventFromEffects(siblingClaimEffects(sibling), inputs,
                         {}, joined);
    }
    const FnClaimSummary claim = joined.claim;
    const FnClaimSummary event = joined.event;
    const auto eventCounts = joined.eventCounts;
    const auto eventKeys = joined.eventKeys;
    if (!proven.sources.has_value()) {
        joined = joinProvenance(joined, receiver);
        for (const auto& arg : args) {
            joined = joinProvenance(joined, arg);
        }
    } else {
        for (const size_t source : *proven.sources) {
            if (isMethod && source == 0) {
                joined = joinProvenance(joined, receiver);
                continue;
            }
            const size_t argIndex =
                isMethod ? source - 1 : source;
            if (argIndex >= args.size()) {
                return unknownProvenance();
            }
            joined = joinProvenance(joined, args[argIndex]);
        }
    }
    joined.exprKnown = false;
    joined.claim = claim;
    joined.event = event;
    joined.eventCounts = eventCounts;
    joined.eventKeys = eventKeys;
    return joined;
}


// Type pattern of an expression, when syntax alone
// proves it. Nullopt means unknown: the caller must
// stay conservative.
std::optional<ResolvedType> BodyProvenance::inferTypePattern(
    const Expr* expr, const ProvenanceEnv& env,
    const std::string& selfType) {
    if (!expr) {
        return std::nullopt;
    }
    const auto plain = [](const std::string& name) {
        ResolvedType pattern;
        pattern.name = name;
        pattern.category = TypeCategory::Owned;
        return pattern;
    };
    if (dynamic_cast<const StringExpr*>(expr) ||
        dynamic_cast<const FStringExpr*>(expr)) {
        return plain("Str");
    }
    if (dynamic_cast<const ClosureExpr*>(expr)) {
        return plain("Fn");
    }
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        const auto found = env.find(ident->name);
        if (found != env.end()) {
            return found->second.typePattern;
        }
        if (ident->name == "None") {
            return plain("Maybe");
        }
        const auto staticIt =
            context.staticPatterns.find(ident->name);
        if (staticIt != context.staticPatterns.end()) {
            return staticIt->second;
        }
        return std::nullopt;
    }
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        const auto object =
            inferTypePattern(member->object.get(), env, selfType);
        if (!object.has_value()) {
            return std::nullopt;
        }
        const BorrowShapeInfo* shape = nullptr;
        if (!object->nominalIdentity.empty()) {
            const auto found =
                context.shapes.find(object->nominalIdentity);
            if (found != context.shapes.end()) {
                shape = &found->second;
            }
        }
        if (!shape) {
            const auto found = context.shapes.find(object->name);
            if (found != context.shapes.end()) {
                shape = &found->second;
            }
        }
        if (shape) {
            const auto field = shape->fields.find(member->member);
            if (field != shape->fields.end()) {
                return substituteType(
                    field->second,
                    buildTypeBindings(shape->typeParams,
                                      object->params));
            }
        }
        return std::nullopt;
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        const auto object =
            inferTypePattern(index->object.get(), env, selfType);
        if (!object.has_value() || object->params.empty()) {
            return std::nullopt;
        }
        if (object->name == "Map" && object->params.size() > 1) {
            return object->params[1];
        }
        return object->params.front();
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        auto target =
            inferTypePattern(borrow->target.get(), env, selfType);
        if (target.has_value()) {
            target->viewKind =
                borrow->isMutable ? "ref mut" : "ref";
            target->category = TypeCategory::View;
        }
        return target;
    }
    if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        ResolvedType pattern = plain(canonicalHead(shape->name));
        const auto identity =
            context.typeIdentities.find(shape->name);
        if (identity != context.typeIdentities.end()) {
            pattern.nominalIdentity = identity->second;
        }
        const auto shapeIt = context.shapes.find(shape->name);
        if (shapeIt != context.shapes.end()) {
            std::unordered_map<std::string, ResolvedType> bound;
            for (const auto& field : shape->fields) {
                const auto fieldIt =
                    shapeIt->second.fields.find(field.name);
                const auto actual = inferTypePattern(
                    field.value.get(), env, selfType);
                if (fieldIt != shapeIt->second.fields.end() &&
                    actual.has_value()) {
                    matchPattern(fieldIt->second, *actual, bound);
                }
            }
            for (const auto& param : shapeIt->second.typeParams) {
                const auto it = bound.find(param);
                if (it != bound.end()) {
                    pattern.params.push_back(it->second);
                } else {
                    ResolvedType placeholder;
                    placeholder.name = param;
                    placeholder.category = TypeCategory::Owned;
                    placeholder.isGeneric = true;
                    pattern.params.push_back(placeholder);
                }
            }
        }
        return pattern;
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        ResolvedType pattern = plain("Tuple");
        for (const auto& element : tuple->elements) {
            const auto inner =
                inferTypePattern(element.get(), env, selfType);
            pattern.params.push_back(
                inner.value_or(plain("Unit")));
        }
        return pattern;
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        ResolvedType pattern = plain(array->isVec    ? "Vec"
                                     : array->isSet  ? "Set"
                                     : array->isMap  ? "Map"
                                                     : "Array");
        if (!array->elements.empty()) {
            if (const auto elem = inferTypePattern(
                    array->elements.front().get(), env, selfType)) {
                pattern.params.push_back(*elem);
            }
        }
        return pattern;
    }
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        const BlockStmt* branch = ifExpr->thenBlock.get();
        if (branch && !branch->statements.empty()) {
            if (const auto* tail = dynamic_cast<const ExprStmt*>(
                    branch->statements.back().get())) {
                return inferTypePattern(tail->expr.get(), env,
                                        selfType);
            }
        }
        return std::nullopt;
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        for (const auto& branch : pick->branches) {
            if (branch.body && !branch.body->statements.empty()) {
                if (const auto* tail =
                        dynamic_cast<const ExprStmt*>(
                            branch.body->statements.back().get())) {
                    return inferTypePattern(tail->expr.get(), env,
                                            selfType);
                }
            }
        }
        return std::nullopt;
    }
    if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        const std::string methodName =
            binary->op == "+"   ? "add"
            : binary->op == "-" ? "sub"
            : binary->op == "*" ? "mul"
            : binary->op == "/" ? "div"
                                : "";
        const auto left =
            inferTypePattern(binary->left.get(), env, selfType);
        if (methodName.empty() || !left.has_value()) {
            return left;
        }
        if (left->isGeneric) {
            const BorrowContract* contract = nullptr;
            if (const BoundInfo* bound = boundProviding(
                    left->name, methodName, contract)) {
                return dispatchReturnPattern(
                    *bound, *contract, methodName, *left);
            }
            return std::nullopt;
        }
        const auto siblings =
            methods.find(left->name + "." + methodName);
        if (siblings != methods.end() &&
            siblings->second.size() == 1) {
            const BorrowSibling& sibling = siblings->second.front();
            const auto argPattern =
                inferTypePattern(binary->right.get(), env, selfType);
            const auto typeArgs = inferTypeArgs(
                sibling.typeParams, sibling.receiverPattern, left,
                sibling.paramPatterns, {argPattern}, nullptr);
            return substituteType(
                sibling.returnPattern,
                buildTypeBindings(sibling.typeParams, typeArgs));
        }
        return left;
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        std::vector<std::optional<ResolvedType>> argPatterns;
        for (const auto& arg : call->args) {
            argPatterns.push_back(
                inferTypePattern(arg.get(), env, selfType));
        }
        if (const auto* callee =
                dynamic_cast<const IdentExpr*>(call->callee.get())) {
            if (callee->name == "Some" && call->args.size() == 1) {
                ResolvedType pattern = plain("Maybe");
                if (!argPatterns.empty() &&
                    argPatterns.front().has_value()) {
                    pattern.params.push_back(*argPatterns.front());
                }
                return pattern;
            }
            if (callee->name == "Ok" || callee->name == "Fail") {
                return plain("Result");
            }
            // A plain `fn` parameter/binding call
            // returns the pattern's last param: without
            // it a claimed handle binding lost its
            // container type and builtin extraction
            // through it poisoned the exported effects.
            if (const auto found = env.find(callee->name);
                found != env.end() &&
                found->second.typePattern.has_value() &&
                found->second.typePattern->name == "Fn" &&
                !found->second.typePattern->params.empty()) {
                return found->second.typePattern->params.back();
            }
            const auto siblings = functions.find(callee->name);
            if (siblings != functions.end() &&
                siblings->second.size() == 1) {
                const BorrowSibling& sibling =
                    siblings->second.front();
                const auto typeArgs = inferTypeArgs(
                    sibling.typeParams, std::nullopt, std::nullopt,
                    sibling.paramPatterns, argPatterns,
                    &call->typeArgs);
                return substituteType(
                    sibling.returnPattern,
                    buildTypeBindings(sibling.typeParams,
                                      typeArgs));
            }
            const auto imported =
                context.importedFunctions.find(callee->name);
            if (imported != context.importedFunctions.end()) {
                const FunctionSignature& signature = imported->second;
                const auto typeArgs = inferTypeArgs(
                    signature.typeParams, std::nullopt,
                    std::nullopt, signature.paramTypes, argPatterns,
                    &call->typeArgs);
                return substituteType(
                    signature.returnType,
                    buildTypeBindings(signature.typeParams,
                                      typeArgs));
            }
            return std::nullopt;
        }
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get())) {
            const auto receiver = inferTypePattern(
                member->object.get(), env, selfType);
            if (receiver.has_value() && receiver->isGeneric) {
                const BorrowContract* contract = nullptr;
                if (const BoundInfo* bound = boundProviding(
                        receiver->name, member->member, contract)) {
                    return dispatchReturnPattern(
                        *bound, *contract, member->member,
                        *receiver);
                }
            }
            if (receiver.has_value()) {
                const auto siblings = methods.find(
                    receiver->name + "." + member->member);
                if (siblings != methods.end() &&
                    siblings->second.size() == 1) {
                    const BorrowSibling& sibling =
                        siblings->second.front();
                    const auto typeArgs = inferTypeArgs(
                        sibling.typeParams,
                        sibling.receiverPattern, receiver,
                        sibling.paramPatterns, argPatterns,
                        &member->typeArgs);
                    return substituteType(
                        sibling.returnPattern,
                        buildTypeBindings(sibling.typeParams,
                                          typeArgs));
                }
            }
            if (member->member == "take" &&
                receiver.has_value()) {
                // The exclusive handle is a `ref mut`
                // view of the Pool, not an owned Pool:
                // stripping the view made a closure
                // returning `pool.take()` directly
                // prove no claim at all in its exported
                // nested summary, unlike one returning
                // a `claim()` handle.
                ResolvedType pattern =
                    stripPatternView(*receiver);
                pattern.viewKind = "ref mut";
                pattern.category = TypeCategory::View;
                return pattern;
            }
            if (member->member == "len" ||
                member->member == "chars_count" ||
                member->member == "capacity") {
                return plain("Int32");
            }
            if (member->member == "is_empty" ||
                member->member == "contains" ||
                member->member == "remove") {
                return plain("Bool");
            }
            if (member->member == "push" ||
                member->member == "reset" ||
                member->member == "clear") {
                return plain("Unit");
            }
            if ((member->member == "alloc" ||
                 member->member == "try_alloc") &&
                receiver.has_value() &&
                !receiver->params.empty()) {
                ResolvedType pattern = plain("Id");
                pattern.params.push_back(
                    receiver->params.front());
                return pattern;
            }
            if (member->member == "pop" &&
                receiver.has_value() &&
                !receiver->params.empty()) {
                ResolvedType pattern = plain("Maybe");
                pattern.params.push_back(
                    receiver->params.front());
                return pattern;
            }
            if (member->member == "span" ||
                member->member == "try_span") {
                ResolvedType pattern =
                    plain(member->member == "span" ? "Span"
                                                   : "Maybe");
                if (receiver.has_value() &&
                    !receiver->params.empty()) {
                    if (member->member == "try_span") {
                        ResolvedType span = plain("Span");
                        span.params.push_back(
                            receiver->params.front());
                        pattern.params.push_back(span);
                    } else {
                        pattern.params.push_back(
                            receiver->params.front());
                    }
                }
                return pattern;
            }
            if (member->member == "as_str") {
                return plain("Str");
            }
            if (member->member == "clone" && receiver.has_value()) {
                return stripPatternView(*receiver);
            }
            if (member->member == "to_string") {
                return plain("String");
            }
            if ((member->member == "get" ||
                 member->member == "get_mut") &&
                receiver.has_value() &&
                receiver->name == "Map" &&
                receiver->params.size() == 2) {
                // Map lookup borrows the value (params[1]),
                // never the key: `Maybe[ref V]` for `get`,
                // `Maybe[ref mut V]` for `get_mut`.
                ResolvedType pattern = plain("Maybe");
                ResolvedType value = receiver->params[1];
                value.viewKind =
                    member->member == "get_mut" ? "ref mut" : "ref";
                value.category = TypeCategory::View;
                pattern.params.push_back(value);
                return pattern;
            }
            if ((member->member == "get" ||
                 member->member == "get_mut" ||
                 member->member == "try_get" ||
                 member->member == "try_get_mut") &&
                receiver.has_value() &&
                !receiver->params.empty()) {
                return receiver->params.front();
            }
        }
        const auto calleePattern =
            inferTypePattern(call->callee.get(), env, selfType);
        if (calleePattern.has_value() &&
            calleePattern->name == "Fn" &&
            !calleePattern->params.empty()) {
            return calleePattern->params.back();
        }
        return std::nullopt;
    }
    return std::nullopt;
}
} // namespace workspace_detail

} // namespace claw::workspace
