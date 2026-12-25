#include "claw_ir/mir/analysis/closure_escape/mir_closure_escape.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace claw::frontend::mir_analysis {

namespace {

struct FunctionRef {
    const MirModule* module = nullptr;
    const MirFunction* function = nullptr;
};

// Binding identity, mirroring admission: the backend binding key
// when lowering stamped one, else the source/temp name (ordinary
// parameters and result temps are keyless and unique by name
// inside one function).
std::string identity(const std::string& bindingKey, const std::string& name) {
    return bindingKey.empty() ? name : bindingKey;
}

std::string valueIdentity(const MirValue& value) {
    return identity(value.bindingKey, value.text);
}

// Contract identity, mirroring sema's sameContract: the
// defining-module identity decides when both sides carry one,
// so an import alias (`Runner as Handler`) is the same contract
// at the bound and at the implementation, and a same-spelled
// contract from another module is a different one. The spelling
// is only the fallback for a side with no identity stamped.
bool sameContract(const std::string& leftName,
                  const std::string& leftIdentity,
                  const std::string& rightName,
                  const std::string& rightIdentity) {
    if (!leftIdentity.empty() && !rightIdentity.empty()) {
        return leftIdentity == rightIdentity;
    }
    return leftName == rightName;
}

bool isOutlinedClosure(const MirFunction& function) {
    return function.name.rfind("closure#", 0) == 0;
}

bool isIdentChar(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// True when a type spelling mentions `name` as a whole,
// unqualified token (`ref mut T`, `Box[T]`; a module-qualified
// `src.lib::T` is a different type that shares the tail name).
bool mentionsToken(const std::string& type, const std::string& name) {
    size_t at = type.find(name);
    while (at != std::string::npos) {
        const bool leftOk = at == 0 || !isIdentChar(type[at - 1]);
        const bool qualified =
            at >= 2 && type[at - 1] == ':' && type[at - 2] == ':';
        const size_t after = at + name.size();
        const bool rightOk =
            after >= type.size() || !isIdentChar(type[after]);
        if (leftOk && !qualified && rightOk) {
            return true;
        }
        at = type.find(name, at + 1);
    }
    return false;
}

using Substitution = std::map<std::string, std::string>;

// Replace whole type-parameter tokens in a type spelling, the
// same substitution monomorphization applies to an
// instantiation (`T`, `ref T`, `Vec[T]`, `fn(T) -> T`); a token
// qualified with `::` is a module type and is left alone.
std::string substituteType(
    const std::string& text, const Substitution& subst) {
    if (subst.empty()) {
        return text;
    }
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (isIdentChar(text[i]) &&
            !(text[i] >= '0' && text[i] <= '9')) {
            size_t j = i;
            while (j < text.size() && isIdentChar(text[j])) {
                ++j;
            }
            const std::string token = text.substr(i, j - i);
            const bool qualified =
                i >= 2 && text[i - 1] == ':' && text[i - 2] == ':';
            const auto found = subst.find(token);
            if (!qualified && found != subst.end()) {
                out += found->second;
            } else {
                out += token;
            }
            i = j;
        } else {
            out += text[i++];
        }
    }
    return out;
}

std::string trim(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return "";
    }
    const size_t last = text.find_last_not_of(" \t");
    return text.substr(first, last - first + 1);
}

std::string stripRefPrefix(std::string type) {
    type = trim(type);
    while (true) {
        if (type.rfind("ref mut ", 0) == 0) {
            type = trim(type.substr(8));
        } else if (type.rfind("ref ", 0) == 0) {
            type = trim(type.substr(4));
        } else {
            return type;
        }
    }
}

std::string tailSegment(const std::string& text) {
    const size_t pos = text.rfind('.');
    return pos == std::string::npos ? text : text.substr(pos + 1);
}

std::string baseTail(const std::string& base) {
    const size_t pos = base.rfind("::");
    return pos == std::string::npos ? base : base.substr(pos + 2);
}

// Split a type spelling into its head and bracket arguments:
// `src.lib::Pair[T, Int32]` -> (`src.lib::Pair`, [`T`, `Int32`]),
// `Int32` -> (`Int32`, []). Nullopt for a spelling that is not a
// plain head application (`fn(T) -> T`, a tuple spelling). This
// mirrors monomorphization's receiver resolution exactly, so the
// implementation this summary resolves for a bound dispatch is
// the one monomorphization would instantiate.
struct TypeHead {
    std::string base;
    std::vector<std::string> args;
};

std::optional<TypeHead> parseTypeHead(const std::string& type) {
    const std::string normalized = trim(type);
    const size_t bracket = normalized.find('[');
    if (bracket == std::string::npos) {
        if (normalized.find_first_of("(),") != std::string::npos) {
            return std::nullopt;
        }
        return TypeHead{normalized, {}};
    }
    if (normalized.empty() || normalized.back() != ']') {
        return std::nullopt;
    }
    TypeHead head;
    head.base = trim(normalized.substr(0, bracket));
    const std::string inner =
        normalized.substr(bracket + 1, normalized.size() - bracket - 2);
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < inner.size(); ++i) {
        const char c = inner[i];
        if (c == '[' || c == '(') {
            ++depth;
        } else if (c == ']' || c == ')') {
            --depth;
        } else if (c == ',' && depth == 0) {
            head.args.push_back(trim(inner.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (depth != 0) {
        return std::nullopt;
    }
    head.args.push_back(trim(inner.substr(start)));
    return head;
}

// Unify a generic-impl `self` type pattern (`ref Pair[T, Int32]`)
// with the concrete receiver type, binding each type parameter,
// exactly as monomorphization does. False when the receiver is
// not an instantiation of the pattern.
bool unifySelfPattern(
    const std::string& pattern, const std::string& concrete,
    const std::set<std::string>& params, Substitution& subst) {
    const std::string patternType = stripRefPrefix(pattern);
    const std::string concreteType = stripRefPrefix(concrete);
    if (params.contains(patternType)) {
        const auto existing = subst.find(patternType);
        if (existing != subst.end()) {
            return existing->second == concreteType;
        }
        subst[patternType] = concreteType;
        return true;
    }
    const auto patternHead = parseTypeHead(patternType);
    const auto concreteHead = parseTypeHead(concreteType);
    if (!patternHead.has_value() || !concreteHead.has_value()) {
        return patternType == concreteType;
    }
    if (baseTail(patternHead->base) != baseTail(concreteHead->base)) {
        return false;
    }
    if (patternHead->base.find("::") != std::string::npos &&
        concreteHead->base.find("::") != std::string::npos &&
        patternHead->base != concreteHead->base) {
        return false;
    }
    if (patternHead->args.size() != concreteHead->args.size()) {
        return false;
    }
    for (size_t i = 0; i < patternHead->args.size(); ++i) {
        if (!unifySelfPattern(
                patternHead->args[i], concreteHead->args[i], params,
                subst)) {
            return false;
        }
    }
    return true;
}

// One instantiation of a function: a concrete function (empty
// substitution), a generic template at the type arguments a
// reachable call site supplies, a generic-impl method at the
// substitution its receiver unifies, or an outlined closure body
// under its creator's substitution. The param-escape summary is
// per instance, because whether a bound-contract dispatch inside
// the body stores its argument depends on the concrete receiver
// type the instantiation supplies: `run_bound[Stash]` escapes
// where `run_bound[Caller]` only calls, in the same program.
//
// `abstractNames` are the type-parameter names in the
// substitution values that no concrete instantiation has bound
// yet. They only arise when lowering stamped no type arguments
// for a generic call (the identity-substitution fallback). A
// bound dispatch whose receiver still mentions one names no
// single implementation; the summary then judges forwarding
// against every implementation of the contract (see
// boundDispatchResolution), so the escape is still proven when
// all of them store, and stays optimistic when any one only
// calls.
//
// `creationReachable` marks instances monomorphization would
// actually instantiate: roots and callees of reachable calls.
// An instance added only as one of several possible bound
// implementations (ambiguous, abstract, or unresolved dispatch)
// is summary-only -- its parameter summary decides the AND over
// candidates, but a borrow creation inside it is not reported,
// because that implementation may not be the one selected. It
// upgrades if a reachable call later selects it for real.
struct Instance {
    size_t function = 0;
    Substitution subst;
    std::set<std::string> abstractNames;
    std::vector<char> paramEscapes;
    bool creationReachable = false;
};

// Monomorphization caps distinct instantiations at 128 and
// rejects beyond it by name at build; this summary stops
// discovering generic instances past a slack cap and treats
// forwarding to an undiscovered instance optimistically, so a
// polymorphic-recursion program keeps its named build rejection
// instead of a false CAT0202 or an unbounded expansion here.
constexpr size_t kMaxGenericInstances = 256;

struct EscapeAnalysis {
    std::vector<FunctionRef> functions;
    std::unordered_map<const MirFunction*, size_t> indexByFunction;
    const MirSignatures* signatures = nullptr;
    std::vector<Instance> instances;
    std::unordered_map<std::string, size_t> instanceByKey;
    size_t genericInstances = 0;

    std::optional<size_t> resolve(const MirCallInst& call) const {
        if (call.calleeSymbol.empty()) {
            return std::nullopt;
        }
        const auto found = signatures->bySymbol.find(call.calleeSymbol);
        if (found == signatures->bySymbol.end()) {
            return std::nullopt;
        }
        const auto index = indexByFunction.find(found->second);
        return index == indexByFunction.end()
            ? std::nullopt
            : std::optional<size_t>(index->second);
    }

    std::optional<size_t> addInstance(
        size_t function, Substitution subst,
        std::set<std::string> abstractNames) {
        std::string key = std::to_string(function);
        for (const auto& [name, type] : subst) {
            key += "|" + name + "=" + type;
        }
        key += "#";
        for (const std::string& name : abstractNames) {
            key += name + ",";
        }
        if (const auto found = instanceByKey.find(key);
            found != instanceByKey.end()) {
            return found->second;
        }
        if (!subst.empty() &&
            genericInstances >= kMaxGenericInstances) {
            return std::nullopt;
        }
        Instance instance;
        instance.function = function;
        instance.subst = std::move(subst);
        instance.abstractNames = std::move(abstractNames);
        instance.paramEscapes.assign(
            functions[function].function->params.size(), 0);
        if (!instance.subst.empty()) {
            ++genericInstances;
        }
        const size_t index = instances.size();
        instances.push_back(std::move(instance));
        instanceByKey.emplace(std::move(key), index);
        return index;
    }

    // Type-parameter names still abstract in the caller's
    // context: names the caller's own substitution left unbound,
    // plus the ones its substitution values carry.
    std::set<std::string> callerAbstract(
        size_t function, const Substitution& subst,
        const std::set<std::string>& abstractNames) const {
        std::set<std::string> abstract = abstractNames;
        for (const std::string& param :
             functions[function].function->typeParams) {
            if (!subst.contains(param)) {
                abstract.insert(param);
            }
        }
        return abstract;
    }

    // The abstract names a callee substitution carries over from
    // the caller: substitution values mentioning a name that is
    // still abstract in the caller.
    static std::set<std::string> carriedAbstract(
        const Substitution& subst,
        const std::set<std::string>& callerAbstractNames) {
        std::set<std::string> carried;
        for (const auto& [name, type] : subst) {
            for (const std::string& abstract : callerAbstractNames) {
                if (mentionsToken(type, abstract)) {
                    carried.insert(abstract);
                }
            }
        }
        return carried;
    }

    // Identity substitution for a generic callee whose call site
    // stamped no usable type arguments: the body is still
    // summarized (a direct store escapes), and a bound dispatch
    // inside resolves against every contract implementation.
    std::optional<size_t> identityInstance(size_t function) {
        Substitution subst;
        std::set<std::string> abstractNames;
        for (const std::string& param :
             functions[function].function->typeParams) {
            subst[param] = param;
            abstractNames.insert(param);
        }
        return addInstance(
            function, std::move(subst), std::move(abstractNames));
    }

    struct CalleeResolution {
        // The callee instance(s) a call may forward to: exactly
        // one for an ordinary resolved call, several for a bound
        // dispatch whose implementation this instantiation does
        // not name (ambiguous, abstract receiver, no candidate,
        // or a receiver that is not an instantiation of the
        // unique candidate's `self` pattern). Forwarding is a
        // proven escape only when EVERY listed instance escapes
        // the parameter: the selected implementation is one of
        // them, so one call-only candidate keeps the summary
        // optimistic. Empty with `optimistic` set means no
        // instance and no proof either (no receiver, no contract
        // to bound the implementation set, a builtin contract
        // whose implementations are not all functions here, no
        // implementation at all, or an instance past the
        // discovery cap): admission/monomorphization decides
        // those, by name, at build.
        std::vector<size_t> instances;
        bool optimistic = false;
        // The listed instances are possible implementations, not
        // selected ones: discovering them must not make their
        // own creations reachable (see Instance).
        bool summaryOnly = false;
    };

    static CalleeResolution singleInstance(
        std::optional<size_t> instance) {
        CalleeResolution resolution;
        if (instance.has_value()) {
            resolution.instances.push_back(*instance);
        } else {
            // Past the discovery cap: forwarding is not proven
            // an escape, exactly as before.
            resolution.optimistic = true;
        }
        return resolution;
    }

    static CalleeResolution optimisticResolution() {
        CalleeResolution resolution;
        resolution.optimistic = true;
        return resolution;
    }

    // Every implementation of the dispatch's contract + member
    // + arity in the program. Coverage: a user contract's
    // implementations are all manual `implements` blocks (no
    // blanket impl, no contract default method, and builtin
    // contract names cannot be redeclared, so no derived or
    // builtin implementation hides outside this set), each
    // lowered to a function named `<type head>.<member>` with
    // the contract identity sema stamped. The one exception is
    // a builtin contract itself (`builtin::Show` and friends),
    // whose implementations are partly derived/builtin and not
    // all functions here; those stay optimistic.
    std::vector<size_t> contractImplementations(
        const MirCallInst& call, const std::string& member) const {
        std::vector<size_t> impls;
        if (call.contractName.empty() &&
            call.contractIdentity.empty()) {
            return impls;
        }
        if (call.contractIdentity.rfind("builtin::", 0) == 0) {
            return impls;
        }
        for (size_t f = 0; f < functions.size(); ++f) {
            const MirFunction& fn = *functions[f].function;
            if (!isOutlinedClosure(fn) &&
                tailSegment(fn.name) == member &&
                sameContract(fn.contractName, fn.contractIdentity,
                             call.contractName,
                             call.contractIdentity) &&
                fn.params.size() == call.args.size() + 1) {
                impls.push_back(f);
            }
        }
        return impls;
    }

    // Multi-candidate resolution over `impls`: a concrete
    // implementation at its root instance, a generic one at the
    // substitution `unified` supplies for it or at its identity
    // instance when the receiver names none. Optimistic when
    // the set is empty (no implementation could store, so no
    // escape is proven; sema rejects the unsatisfied bound) or
    // a candidate instance is past the discovery cap (an AND
    // over a subset would be unsound).
    CalleeResolution candidateResolution(
        const std::vector<size_t>& impls,
        const std::map<size_t, Substitution>& unified,
        const std::set<std::string>& callerAbstractNames) {
        if (impls.empty()) {
            return optimisticResolution();
        }
        CalleeResolution resolution;
        resolution.summaryOnly = true;
        for (const size_t f : impls) {
            const MirFunction& impl = *functions[f].function;
            std::optional<size_t> instance;
            if (impl.typeParams.empty()) {
                instance = addInstance(f, {}, {});
            } else if (const auto found = unified.find(f);
                       found != unified.end()) {
                instance = addInstance(
                    f, found->second,
                    carriedAbstract(
                        found->second, callerAbstractNames));
            } else {
                instance = identityInstance(f);
            }
            if (!instance.has_value()) {
                return optimisticResolution();
            }
            resolution.instances.push_back(*instance);
        }
        return resolution;
    }

    // Resolve a bound-contract dispatch (`v.run(f)` inside a
    // generic template, an unresolved Generic.method) under
    // this instantiation, using monomorphization's own receiver
    // resolution first: candidate methods by receiver base tail
    // + member + contract identity (an import alias is the same
    // contract) + arity, exact module-qualified symbol first, a
    // unique candidate otherwise, generic-impl substitution
    // unified from the `self` pattern. When that names one
    // implementation, forwarding is judged against it alone.
    //
    // When it does not -- the receiver is still abstract, the
    // match is ambiguous across modules, no candidate resolves,
    // or the receiver is not an instantiation of the unique
    // candidate's `self` pattern -- forwarding is judged
    // against every implementation that could be selected:
    // the ambiguous tail candidates whose `self` pattern the
    // receiver does instantiate (plus any bare-type-parameter
    // pattern, which no source form produces today), or, for
    // the abstract/no-candidate/unify-fail shapes, every
    // implementation of the contract. The escape is proven
    // exactly when all of them store; one call-only
    // implementation keeps the summary optimistic, because the
    // instantiation may select that one (a nested template
    // instantiated at the call-only type, the left of two
    // same-tailed shapes). Source forms of the unresolved
    // shapes are mostly rejected by sema already (unsatisfied
    // bound, duplicate impl) or resolve by qualified receiver;
    // this is the MIR-level proof for the ones that reach here,
    // and it never rejects a dispatch some implementation
    // would only call through.
    CalleeResolution boundDispatchResolution(
        const MirCallInst& call, const Substitution& subst,
        const std::set<std::string>& callerAbstractNames) {
        if (!call.builtinReceiver.has_value()) {
            return optimisticResolution();
        }
        const std::string receiverType =
            substituteType(call.builtinReceiver->type, subst);
        const std::string member = tailSegment(call.callee);
        bool abstractReceiver = false;
        for (const std::string& abstract : callerAbstractNames) {
            if (mentionsToken(receiverType, abstract)) {
                abstractReceiver = true;
                break;
            }
        }
        if (!abstractReceiver) {
            const std::string stripped = stripRefPrefix(receiverType);
            const auto head = parseTypeHead(stripped);
            const std::string base =
                head.has_value() ? head->base : stripped;
            const std::string wantedName =
                baseTail(base) + "." + member;
            const std::string wantedSymbol = base + "." + member;
            std::vector<size_t> candidates;
            for (size_t f = 0; f < functions.size(); ++f) {
                const MirFunction& fn = *functions[f].function;
                if (fn.name == wantedName &&
                    sameContract(fn.contractName, fn.contractIdentity,
                                 call.contractName,
                                 call.contractIdentity) &&
                    fn.params.size() == call.args.size() + 1) {
                    candidates.push_back(f);
                }
            }
            std::optional<size_t> chosen;
            bool exactAmbiguous = false;
            for (const size_t f : candidates) {
                if (functions[f].function->linkage.symbol ==
                    wantedSymbol) {
                    if (chosen.has_value()) {
                        exactAmbiguous = true;
                        break;
                    }
                    chosen = f;
                }
            }
            if (exactAmbiguous) {
                chosen = std::nullopt;
            }
            if (!chosen.has_value() && candidates.size() == 1) {
                chosen = candidates.front();
            }
            if (chosen.has_value()) {
                const MirFunction& impl =
                    *functions[*chosen].function;
                if (impl.typeParams.empty()) {
                    return singleInstance(
                        addInstance(*chosen, {}, {}));
                }
                Substitution implSubst;
                const std::set<std::string> params(
                    impl.typeParams.begin(), impl.typeParams.end());
                if (!impl.params.empty() &&
                    unifySelfPattern(
                        impl.params.front().type, receiverType,
                        params, implSubst)) {
                    return singleInstance(addInstance(
                        *chosen, implSubst,
                        carriedAbstract(
                            implSubst, callerAbstractNames)));
                }
                // Not an instantiation of the unique candidate's
                // `self` pattern: fall through to every contract
                // implementation below.
            } else if (candidates.size() > 1) {
                // Ambiguous: only candidates whose `self`
                // pattern this receiver instantiates could be
                // selected; a generic pattern that does not
                // unify names a different type.
                std::vector<size_t> applicable;
                std::map<size_t, Substitution> unified;
                for (const size_t f : candidates) {
                    const MirFunction& impl =
                        *functions[f].function;
                    Substitution implSubst;
                    const std::set<std::string> params(
                        impl.typeParams.begin(),
                        impl.typeParams.end());
                    if (!impl.params.empty() &&
                        unifySelfPattern(
                            impl.params.front().type, receiverType,
                            params, implSubst)) {
                        applicable.push_back(f);
                        if (!impl.typeParams.empty()) {
                            unified.emplace(
                                f, std::move(implSubst));
                        }
                    }
                }
                // A bare-type-parameter `self` pattern could
                // apply to any receiver whatever its head tail;
                // include such contract implementations in the
                // AND set even though no source form lowers to
                // one today.
                for (const size_t f :
                     contractImplementations(call, member)) {
                    if (std::find(
                            candidates.begin(), candidates.end(),
                            f) != candidates.end()) {
                        continue;
                    }
                    const MirFunction& impl =
                        *functions[f].function;
                    if (impl.params.empty()) {
                        continue;
                    }
                    const std::string pattern =
                        stripRefPrefix(impl.params.front().type);
                    if (std::find(
                            impl.typeParams.begin(),
                            impl.typeParams.end(), pattern) !=
                        impl.typeParams.end()) {
                        applicable.push_back(f);
                    }
                }
                if (!applicable.empty()) {
                    return candidateResolution(
                        applicable, unified, callerAbstractNames);
                }
                // No candidate pattern applies: fall through.
            }
        }
        return candidateResolution(
            contractImplementations(call, member), {},
            callerAbstractNames);
    }

    // Callee resolution is fixed per (instance, call): the
    // substitution never changes and instances are never
    // removed, so the fixpoint's repeated scans reuse it
    // instead of rebuilding instance keys and rescanning bound
    // candidates. Only the parameter summaries read live.
    std::map<std::pair<size_t, const MirCallInst*>, CalleeResolution>
        resolutionCache;

    CalleeResolution calleeResolution(
        size_t instanceIndex, const MirCallInst& call) {
        const auto key = std::make_pair(instanceIndex, &call);
        if (const auto found = resolutionCache.find(key);
            found != resolutionCache.end()) {
            return found->second;
        }
        const size_t function = instances[instanceIndex].function;
        const Substitution subst = instances[instanceIndex].subst;
        const std::set<std::string> abstractNames =
            instances[instanceIndex].abstractNames;
        CalleeResolution resolution =
            calleeInstance(call, function, subst, abstractNames);
        resolutionCache.emplace(key, resolution);
        return resolution;
    }

    // The callee instance a call forwards to, under the caller's
    // substitution. A generic free call instantiates its
    // template at the stamped type arguments (substituted by the
    // caller's own), a resolved generic method unifies its impl
    // substitution from the receiver, an unresolved generic
    // method is bound dispatch, and an outlined closure body
    // inherits its creator's substitution.
    CalleeResolution calleeInstance(
        const MirCallInst& call, size_t callerFunction,
        const Substitution& subst,
        const std::set<std::string>& abstractNames) {
        const std::string tag = call.builtinTag.value_or("");
        const std::set<std::string> abstract =
            callerAbstract(callerFunction, subst, abstractNames);
        if (tag == "Closure.create" || tag == "Closure.create_move") {
            const auto outlined = resolve(call);
            if (!outlined.has_value()) {
                return optimisticResolution();
            }
            return singleInstance(
                addInstance(*outlined, subst, abstract));
        }
        const auto callee = resolve(call);
        if (tag == "Generic.method" && !callee.has_value()) {
            return boundDispatchResolution(call, subst, abstract);
        }
        if (!callee.has_value()) {
            // Builtin, foreign, print: no summary, and handing a
            // derived value there is an escape, as admission
            // treats it. (Only reached for a plain call; other
            // builtin tags never consult this.)
            return CalleeResolution{};
        }
        const MirFunction& fn = *functions[*callee].function;
        if (fn.typeParams.empty()) {
            return singleInstance(addInstance(*callee, {}, {}));
        }
        if (tag == "Generic.method" && call.builtinReceiver.has_value()) {
            const std::string receiverType =
                substituteType(call.builtinReceiver->type, subst);
            Substitution implSubst;
            const std::set<std::string> params(
                fn.typeParams.begin(), fn.typeParams.end());
            if (!fn.params.empty() &&
                unifySelfPattern(
                    fn.params.front().type, receiverType, params,
                    implSubst) &&
                implSubst.size() == fn.typeParams.size()) {
                return singleInstance(addInstance(
                    *callee, implSubst,
                    carriedAbstract(implSubst, abstract)));
            }
        }
        if (call.typeArgs.size() == fn.typeParams.size()) {
            Substitution calleeSubst;
            for (size_t i = 0; i < fn.typeParams.size(); ++i) {
                calleeSubst[fn.typeParams[i]] =
                    substituteType(call.typeArgs[i], subst);
            }
            return singleInstance(addInstance(
                *callee, calleeSubst,
                carriedAbstract(calleeSubst, abstract)));
        }
        return singleInstance(identityInstance(*callee));
    }

    // Reachable instances, mirroring monomorphization:
    // ordinary functions are roots whether or not they are
    // called (admission validates every admitted function); a
    // generic template, generic-impl method, bound-contract
    // implementation, or outlined closure body is reachable
    // only through a reachable call that instantiates it, so an
    // uninstantiated template's creations are not reported and
    // a storing implementation no instantiation selects does
    // not poison a call-only instantiation.
    void discoverInstances() {
        // Work items carry whether this discovery path selects
        // the instance for real (creation-reachable) or only
        // summarizes it as a possible bound implementation. An
        // instance first summarized and later selected is
        // reprocessed so its own callees upgrade with it.
        std::vector<std::pair<size_t, bool>> work;
        std::unordered_map<size_t, bool> processed;
        const auto enqueue = [&](
                                 std::optional<size_t> instance,
                                 bool reachable) {
            if (!instance.has_value()) {
                return;
            }
            if (reachable) {
                instances[*instance].creationReachable = true;
            }
            const auto found = processed.find(*instance);
            if (found != processed.end() &&
                (found->second || !reachable)) {
                return;
            }
            processed[*instance] = reachable;
            work.emplace_back(*instance, reachable);
        };
        for (size_t f = 0; f < functions.size(); ++f) {
            const MirFunction& function = *functions[f].function;
            if (function.typeParams.empty() &&
                !isOutlinedClosure(function)) {
                enqueue(addInstance(f, {}, {}), true);
            }
        }
        while (!work.empty()) {
            const auto [index, reachable] = work.back();
            work.pop_back();
            const size_t function = instances[index].function;
            for (const MirBlock& block :
                 functions[function].function->blocks) {
                for (const MirInst& inst : block.insts) {
                    const auto* call = std::get_if<MirCallInst>(&inst);
                    if (call == nullptr) {
                        continue;
                    }
                    const std::string tag =
                        call->builtinTag.value_or("");
                    if (!tag.empty() && tag != "Generic.call" &&
                        tag != "Generic.method" &&
                        tag != "Closure.create" &&
                        tag != "Closure.create_move") {
                        continue;
                    }
                    const CalleeResolution callee =
                        calleeResolution(index, *call);
                    for (const size_t instance : callee.instances) {
                        enqueue(
                            instance,
                            reachable && !callee.summaryOnly);
                    }
                }
            }
        }
    }

    // True when handing a derived value to parameter `param` of
    // the resolved callee is not proven escaping: an optimistic
    // resolution, or at least one possible implementation whose
    // parameter does not (yet) escape. The fixpoint only marks
    // escapes, so a multi-candidate forwarding flips to proven
    // exactly when the last candidate is marked storing, and a
    // recursive forwarding cycle with no storing base never
    // flips.
    bool forwardsSafely(
        const CalleeResolution& callee, size_t param) const {
        if (callee.optimistic) {
            return true;
        }
        if (callee.instances.empty()) {
            return false;
        }
        for (const size_t index : callee.instances) {
            const Instance& instance = instances[index];
            if (param >= instance.paramEscapes.size() ||
                !instance.paramEscapes[param]) {
                return true;
            }
        }
        return false;
    }

    // Tracks identities derived from `seed` inside one instance
    // of a function; true when a derived value escapes. The use
    // classification mirrors admission's derived_value_escapes
    // over LIR, with MIR binding initialization as the
    // local-slot store. Only the call classification is
    // instantiation-sensitive: forwarding is judged against the
    // callee instance this substitution selects.
    bool derivedValueEscapes(size_t instanceIndex, const std::string& seed) {
        const size_t functionIndex = instances[instanceIndex].function;
        const MirFunction& function = *functions[functionIndex].function;
        std::unordered_set<std::string> derived{seed};
        bool changed = true;
        while (changed) {
            changed = false;
            for (const MirBlock& block : function.blocks) {
                for (const MirInst& inst : block.insts) {
                    const auto isDerived = [&](const MirValue& value) {
                        return derived.contains(valueIdentity(value));
                    };
                    const auto propagate = [&](const std::string& target) {
                        if (!target.empty() &&
                            derived.insert(target).second) {
                            changed = true;
                        }
                    };
                    if (const auto* binding =
                            std::get_if<MirBindingInst>(&inst)) {
                        if (binding->init.has_value() &&
                            isDerived(*binding->init)) {
                            propagate(identity(
                                binding->bindingKey, binding->name));
                        }
                    } else if (
                        const auto* store = std::get_if<MirStoreInst>(&inst)) {
                        if (isDerived(store->value)) {
                            if (store->throughBorrow) {
                                return true;
                            } else {
                                propagate(identity(
                                    store->targetBindingKey, store->target));
                            }
                        }
                    } else if (
                        const auto* call = std::get_if<MirCallInst>(&inst)) {
                        const std::string tag =
                            call->builtinTag.value_or("");
                        if (tag == "Closure.call") {
                            // Calling the derived closure is the
                            // local use; handing it to another
                            // closure as an argument is not: that
                            // closure's parameter is unknown here,
                            // exactly as admission treats it.
                            for (const MirValue& arg : call->args) {
                                if (isDerived(arg)) {
                                    return true;
                                }
                            }
                            continue;
                        }
                        if (tag == "Closure.create" ||
                            tag == "Closure.create_move") {
                            // Captured by another closure: the
                            // derived value now lives in that
                            // closure's environment.
                            for (const MirValue& arg : call->args) {
                                if (isDerived(arg)) {
                                    return true;
                                }
                            }
                            continue;
                        }
                        const CalleeResolution callee =
                            tag.empty() || tag == "Generic.call" ||
                                    tag == "Generic.method"
                                ? calleeResolution(instanceIndex, *call)
                                : CalleeResolution{};
                        if (call->builtinReceiver.has_value() &&
                            isDerived(*call->builtinReceiver)) {
                            // A generic method's receiver is its
                            // `self` parameter (parameter 0); any
                            // other builtin receiver (push, alloc,
                            // Show, ...) keeps the value.
                            if (tag != "Generic.method" ||
                                !forwardsSafely(callee, 0)) {
                                return true;
                            }
                        }
                        // A generic method spells its receiver as
                        // the builtin receiver, so explicit
                        // arguments start at parameter 1; every
                        // other resolved call (free function, or
                        // a method whose receiver is args[0])
                        // aligns arguments with parameters.
                        const size_t paramOffset =
                            tag == "Generic.method" ? 1 : 0;
                        for (size_t a = 0; a < call->args.size(); ++a) {
                            if (!isDerived(call->args[a])) {
                                continue;
                            }
                            if (!forwardsSafely(callee, a + paramOffset)) {
                                return true;
                            }
                        }
                    } else if (
                        const auto* ret = std::get_if<MirReturnInst>(&inst)) {
                        if (isDerived(ret->value)) {
                            return true;
                        }
                    } else if (
                        const auto* field =
                            std::get_if<MirStoreFieldInst>(&inst)) {
                        if (isDerived(field->object) ||
                            isDerived(field->value)) {
                            return true;
                        }
                    } else if (
                        const auto* index =
                            std::get_if<MirStoreIndexInst>(&inst)) {
                        if (isDerived(index->object) ||
                            isDerived(index->index)) {
                            return true;
                        }
                    } else if (
                        const auto* choice =
                            std::get_if<MirChoiceMakeInst>(&inst)) {
                        for (const MirValue& payload : choice->payloads) {
                            if (isDerived(payload)) {
                                return true;
                            }
                        }
                    } else if (
                        const auto* branch =
                            std::get_if<MirBranchInst>(&inst)) {
                        if (isDerived(branch->condition)) {
                            return true;
                        }
                    } else if (
                        const auto* scan = std::get_if<MirScanInst>(&inst)) {
                        if (isDerived(scan->iterable)) {
                            return true;
                        }
                    } else if (
                        const auto* scan =
                            std::get_if<MirScanInitInst>(&inst)) {
                        if (isDerived(scan->iterable)) {
                            return true;
                        }
                    } else if (
                        const auto* pick = std::get_if<MirPickInst>(&inst)) {
                        if (isDerived(pick->value)) {
                            return true;
                        }
                    } else if (
                        const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
                        if (isDerived(tryInst->value)) {
                            return true;
                        }
                    } else if (
                        const auto* field = std::get_if<MirFieldInst>(&inst)) {
                        if (isDerived(field->object)) {
                            return true;
                        }
                    } else if (
                        const auto* index = std::get_if<MirIndexInst>(&inst)) {
                        if (isDerived(index->object) ||
                            isDerived(index->index)) {
                            return true;
                        }
                    } else if (
                        const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
                        if (isDerived(unary->operand)) {
                            return true;
                        }
                    } else if (
                        const auto* binary =
                            std::get_if<MirBinaryInst>(&inst)) {
                        if (isDerived(binary->left) ||
                            isDerived(binary->right)) {
                            return true;
                        }
                    }
                    // Discard/drop/drop-flag/goto/stop/skip carry
                    // no derived value operand that can escape:
                    // dropping the closure cannot keep it alive.
                }
            }
        }
        return false;
    }

    // Fixpoint over instances: a parameter of an instance
    // escapes when the value derived from it escapes inside
    // that instance. Starting from non-escaping and only
    // marking escapes keeps forwarding and (mutual) recursion
    // admitted while a storing/returning callee instance
    // poisons every parameter that forwards to it -- and only
    // those: the same template at a call-only instantiation
    // stays clean. Every parameter is summarized: a generic
    // type parameter can be instantiated with a closure type,
    // and the summary is only consulted for a borrow-closure
    // argument, which type checking only admits where a closure
    // value fits.
    void computeParamEscapes() {
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t i = 0; i < instances.size(); ++i) {
                const MirFunction& function =
                    *functions[instances[i].function].function;
                for (size_t p = 0; p < function.params.size(); ++p) {
                    if (instances[i].paramEscapes[p]) {
                        continue;
                    }
                    const std::string seed = identity(
                        function.params[p].bindingKey,
                        function.params[p].name);
                    if (derivedValueEscapes(i, seed)) {
                        instances[i].paramEscapes[p] = 1;
                        changed = true;
                    }
                }
            }
        }
    }
};

bool isBorrowCreation(const MirInst& inst) {
    const auto* call = std::get_if<MirCallInst>(&inst);
    return call != nullptr && call->builtinTag.has_value() &&
        *call->builtinTag == "Closure.create" && !call->args.empty() &&
        call->result.has_value();
}

} // namespace

std::vector<MirFinding> checkMirClosureEscapes(
    const MirProgram& program, const MirSignatures& signatures) {
    EscapeAnalysis analysis;
    analysis.signatures = &signatures;
    for (const MirModule& module : program.modules) {
        for (const MirDecl& decl : module.decls) {
            if (const auto* fn = std::get_if<MirFunction>(&decl)) {
                const size_t index = analysis.functions.size();
                analysis.functions.push_back(FunctionRef{&module, fn});
                analysis.indexByFunction.emplace(fn, index);
            }
        }
    }
    // The summary is only consulted for a borrow-capture
    // creation; a program without one anywhere (the common
    // case) pays no instance discovery or fixpoint.
    bool anyBorrowCreation = false;
    for (const FunctionRef& ref : analysis.functions) {
        for (const MirBlock& block : ref.function->blocks) {
            for (const MirInst& inst : block.insts) {
                if (isBorrowCreation(inst)) {
                    anyBorrowCreation = true;
                    break;
                }
            }
            if (anyBorrowCreation) {
                break;
            }
        }
        if (anyBorrowCreation) {
            break;
        }
    }
    if (!anyBorrowCreation) {
        return {};
    }
    analysis.discoverInstances();
    // A creation only inside an uninstantiated template or an
    // unreferenced outlined body is dropped by monomorphization
    // before admission, so it is not reported here either.
    bool reachableCreation = false;
    for (const Instance& instance : analysis.instances) {
        if (!instance.creationReachable) {
            continue;
        }
        const MirFunction& function =
            *analysis.functions[instance.function].function;
        for (const MirBlock& block : function.blocks) {
            for (const MirInst& inst : block.insts) {
                if (isBorrowCreation(inst)) {
                    reachableCreation = true;
                    break;
                }
            }
            if (reachableCreation) {
                break;
            }
        }
        if (reachableCreation) {
            break;
        }
    }
    if (!reachableCreation) {
        return {};
    }
    analysis.computeParamEscapes();

    std::vector<MirFinding> findings;
    // One finding per creation site, however many instances of
    // its creator escape: the diagnostic names the creation,
    // and a second instantiation escaping the same creation is
    // the same user error at the same span.
    std::set<std::pair<size_t, std::pair<size_t, size_t>>> reported;
    for (size_t i = 0; i < analysis.instances.size(); ++i) {
        if (!analysis.instances[i].creationReachable) {
            // Summary-only possible implementation: its
            // parameter summary fed the candidate AND, but a
            // creation inside it escapes only if this
            // implementation is the selected one, which an
            // ambiguous/abstract dispatch does not prove.
            continue;
        }
        const size_t functionIndex = analysis.instances[i].function;
        const FunctionRef& ref = analysis.functions[functionIndex];
        const MirFunction& function = *ref.function;
        for (size_t b = 0; b < function.blocks.size(); ++b) {
            const MirBlock& block = function.blocks[b];
            for (size_t n = 0; n < block.insts.size(); ++n) {
                const MirInst& inst = block.insts[n];
                if (!isBorrowCreation(inst) ||
                    reported.contains({functionIndex, {b, n}})) {
                    // Non-capturing closures own no environment
                    // and may escape freely; `move` closures own
                    // their captures. Only a borrow capture can
                    // dangle.
                    continue;
                }
                const auto* call = std::get_if<MirCallInst>(&inst);
                if (!analysis.derivedValueEscapes(i, *call->result)) {
                    continue;
                }
                reported.insert({functionIndex, {b, n}});
                MirFinding finding;
                finding.severity = MirFindingSeverity::Definite;
                finding.code = "borrow-closure-escape";
                finding.moduleName = ref.module->name;
                finding.sourcePath = ref.module->sourcePath;
                finding.functionName = function.name;
                finding.blockLabel = block.label;
                finding.span = call->span;
                if (finding.span.line == 0) {
                    finding.span = IrSpan{
                        function.spanLine, function.spanColumn};
                }
                // The same wording admission gives this escape,
                // so check and build print one diagnostic.
                finding.message =
                    "This borrow-capture closure escapes its owner: "
                    "it is stored, returned, captured, or called "
                    "after a captured owner is gone, so it may be "
                    "called through a dangling environment. Hint: "
                    "write `move |...| ...` to take ownership of "
                    "the captures, or keep the closure local and "
                    "only call it (or pass it to a parameter that "
                    "only calls it).";
                findings.push_back(std::move(finding));
            }
        }
    }
    return findings;
}

} // namespace claw::frontend::mir_analysis
