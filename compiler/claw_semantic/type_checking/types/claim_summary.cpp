#include "claw_semantic/type_checking/types.h"

#include <algorithm>

// The claim-summary algebra shared by the ownership
// fixpoint and the workspace export walk (see
// FnClaimSummary in types.h). Deterministic by
// construction: roots and dependencies live in ordered
// maps/sets, dispatch terms deduplicate and compare by
// a canonical key, so the same body always derives the
// same summary regardless of walk order.

namespace claw::frontend {

namespace {

using Summary = FnClaimSummary;
using DispatchTerm = FnClaimSummary::DispatchTerm;

std::string typeKey(const ResolvedType& type) {
    std::string key = type.describeQualified();
    key += type.isGeneric ? "?" : "!";
    key += "|" + type.viewKind;
    return key;
}

std::string summaryKey(const Summary& summary, int depth);

std::string dispatchKey(const DispatchTerm& term, int depth) {
    std::string key = term.path + "\x1f" + term.resultPath +
        "\x1f" + std::to_string(term.depthDelta) + ":" +
        std::to_string(term.onlyDepth) + (term.effect ? "E" : "V") +
        "\x1f" +
        term.contractIdentity + "\x1f" + term.contractName +
        "\x1f" + term.methodName + "\x1f" +
        typeKey(term.receiverType);
    for (const ResolvedType& arg : term.contractArgs) {
        key += "\x1e" + typeKey(arg);
    }
    key += "\x1f";
    for (const Summary& input : term.inputs) {
        key += summaryKey(input, depth + 1) + "\x1e";
    }
    return key;
}

std::string summaryKey(const Summary& summary, int depth) {
    if (depth > 64) {
        return "<deep>";
    }
    std::string key = summary.unknown ? "U" : "K";
    for (const auto& [path, byDepth] : summary.claims) {
        for (const auto& [claimDepth, roots] : byDepth) {
            key += "\x1f" + path + ":" +
                std::to_string(claimDepth) + ":";
            for (const std::string& root : roots) {
                key += root + ",";
            }
        }
    }
    for (const auto& [path, byDepth] : summary.paramDeps) {
        for (const auto& [claimDepth, deps] : byDepth) {
            key += "\x1f@" + path + ":" +
                std::to_string(claimDepth) + ":";
            for (const auto& [inputPath, input, delta] : deps) {
                key += inputPath + ":" + std::to_string(input) +
                    "+" + std::to_string(delta) + ",";
            }
        }
    }
    std::vector<std::string> terms;
    for (const DispatchTerm& term : summary.dispatches) {
        terms.push_back(dispatchKey(term, depth));
    }
    std::sort(terms.begin(), terms.end());
    for (const std::string& term : terms) {
        key += "\x1f" "D" + term;
    }
    return key;
}

bool pathHasPrefix(const std::string& path,
                   const std::string& prefix) {
    if (prefix.empty()) {
        return true;
    }
    return path.size() > prefix.size() &&
        path.rfind(prefix, 0) == 0 &&
        (path[prefix.size()] == '.' ||
         path[prefix.size()] == '[');
}

void addDispatch(Summary& target, DispatchTerm term) {
    const std::string key = dispatchKey(term, 0);
    for (const DispatchTerm& existing : target.dispatches) {
        if (dispatchKey(existing, 0) == key) {
            return;
        }
    }
    if (target.dispatches.size() >= 64) {
        // A summary that keeps growing dispatch terms
        // (a recursive maker through a bound) is not
        // proven: poison instead of guessing.
        target.unknown = true;
        target.dispatches.clear();
        return;
    }
    target.dispatches.push_back(std::move(term));
    std::sort(target.dispatches.begin(), target.dispatches.end(),
              [](const DispatchTerm& left,
                 const DispatchTerm& right) {
                  return dispatchKey(left, 0) <
                      dispatchKey(right, 0);
              });
}

} // namespace

bool FnClaimSummary::operator==(const FnClaimSummary& other) const {
    return summaryKey(*this, 0) == summaryKey(other, 0);
}

bool ClaimEffectSummary::operator==(
    const ClaimEffectSummary& other) const {
    if (unknown != other.unknown ||
        rootLiveMax != other.rootLiveMax ||
        paramLiveMax != other.paramLiveMax ||
        dispatches.size() != other.dispatches.size()) {
        return false;
    }
    std::vector<std::string> left;
    std::vector<std::string> right;
    for (const DispatchEffect& effect : dispatches) {
        left.push_back(dispatchKey(effect.term, 0) + ":" +
                       std::to_string(effect.depth) + ":" +
                       std::to_string(effect.liveMax));
    }
    for (const DispatchEffect& effect : other.dispatches) {
        right.push_back(dispatchKey(effect.term, 0) + ":" +
                        std::to_string(effect.depth) + ":" +
                        std::to_string(effect.liveMax));
    }
    std::sort(left.begin(), left.end());
    std::sort(right.begin(), right.end());
    return left == right;
}

Summary unknownClaimSummary() {
    Summary summary;
    summary.unknown = true;
    return summary;
}

void unionClaimSummary(Summary& target, const Summary& source) {
    target.unknown = target.unknown || source.unknown;
    for (const auto& [path, byDepth] : source.claims) {
        for (const auto& [depth, roots] : byDepth) {
            target.claims[path][depth].insert(
                roots.begin(), roots.end());
        }
    }
    for (const auto& [path, byDepth] : source.paramDeps) {
        for (const auto& [depth, deps] : byDepth) {
            target.paramDeps[path][depth].insert(
                deps.begin(), deps.end());
        }
    }
    for (const DispatchTerm& term : source.dispatches) {
        addDispatch(target, term);
    }
}

Summary prefixedClaimSummary(const Summary& source,
                             const std::string& prefix) {
    Summary result;
    result.unknown = source.unknown;
    for (const auto& [path, byDepth] : source.claims) {
        result.claims[prefix + path] = byDepth;
    }
    for (const auto& [path, byDepth] : source.paramDeps) {
        result.paramDeps[prefix + path] = byDepth;
    }
    for (DispatchTerm term : source.dispatches) {
        term.path = prefix + term.path;
        addDispatch(result, std::move(term));
    }
    return result;
}

// The sub-summary at one place path, rebased to "".
Summary claimSummaryAtPath(const Summary& source,
                           const std::string& path) {
    Summary result;
    result.unknown = source.unknown;
    for (const auto& [candidate, byDepth] : source.claims) {
        if (candidate == path) {
            result.claims[""] = byDepth;
        } else if (pathHasPrefix(candidate, path)) {
            result.claims[candidate.substr(path.size())] = byDepth;
        }
    }
    for (const auto& [candidate, byDepth] : source.paramDeps) {
        if (candidate == path) {
            result.paramDeps[""] = byDepth;
        } else if (pathHasPrefix(candidate, path)) {
            result.paramDeps[candidate.substr(path.size())] =
                byDepth;
        }
    }
    for (DispatchTerm term : source.dispatches) {
        if (term.path == path) {
            term.path.clear();
            addDispatch(result, std::move(term));
        } else if (pathHasPrefix(term.path, path)) {
            term.path = term.path.substr(path.size());
            addDispatch(result, std::move(term));
        } else if (pathHasPrefix(path, term.path)) {
            // The dispatch result sits above the place:
            // the place is a subvalue of its result.
            term.resultPath += path.substr(term.path.size());
            term.path.clear();
            addDispatch(result, std::move(term));
        }
    }
    return result;
}

// Calling the value once: depth d of the result is depth
// d + 1 of the callee value. Depth-1 claims become the
// immediate claim of the call result itself, which the
// caller stamps from the callee summary before shifting.
Summary shiftedDownClaimSummary(const Summary& source) {
    Summary result;
    result.unknown = source.unknown;
    for (const auto& [path, byDepth] : source.claims) {
        for (const auto& [depth, roots] : byDepth) {
            if (depth >= 2) {
                result.claims[path][depth - 1].insert(
                    roots.begin(), roots.end());
            }
        }
    }
    for (const auto& [path, byDepth] : source.paramDeps) {
        for (const auto& [depth, deps] : byDepth) {
            for (const auto& [inputPath, input, delta] : deps) {
                if (depth == 0) {
                    result.paramDeps[path][0].insert(
                        {inputPath, input, delta + 1});
                } else if (depth >= 2) {
                    result.paramDeps[path][depth - 1].insert(
                        {inputPath, input, delta + 1});
                }
            }
        }
    }
    for (DispatchTerm term : source.dispatches) {
        term.depthDelta -= 1;
        if (term.onlyDepth == 1) {
            continue; // became the immediate claim
        }
        if (term.onlyDepth > 1) {
            term.onlyDepth -= 1;
        }
        addDispatch(result, std::move(term));
    }
    return result;
}

// A closure whose body returns `inner`: depth d + 1 of
// the closure is depth d of the returned value.
Summary shiftedUpClaimSummary(const Summary& inner) {
    Summary result;
    result.unknown = inner.unknown;
    for (const auto& [path, byDepth] : inner.claims) {
        for (const auto& [depth, roots] : byDepth) {
            if (depth >= 1 && depth < kMaxClaimDepth) {
                result.claims[path][depth + 1].insert(
                    roots.begin(), roots.end());
            }
        }
    }
    for (const auto& [path, byDepth] : inner.paramDeps) {
        for (const auto& [depth, deps] : byDepth) {
            for (const auto& [inputPath, input, delta] : deps) {
                if (depth == 0) {
                    result.paramDeps[path][0].insert(
                        {inputPath, input, delta - 1});
                } else if (depth < kMaxClaimDepth) {
                    result.paramDeps[path][depth + 1].insert(
                        {inputPath, input, delta - 1});
                }
            }
        }
    }
    for (DispatchTerm term : inner.dispatches) {
        term.depthDelta += 1;
        if (term.onlyDepth > 0) {
            term.onlyDepth += 1;
        }
        if (term.depthDelta <=
            static_cast<int>(kMaxClaimDepth)) {
            addDispatch(result, std::move(term));
        }
    }
    return result;
}

Summary substituteClaimSummaryTypes(
    Summary summary,
    const std::unordered_map<std::string, ResolvedType>& bindings) {
    if (bindings.empty()) {
        return summary;
    }
    for (DispatchTerm& term : summary.dispatches) {
        term.receiverType =
            substituteType(term.receiverType, bindings);
        for (ResolvedType& arg : term.contractArgs) {
            arg = substituteType(arg, bindings);
        }
        for (Summary& input : term.inputs) {
            input = substituteClaimSummaryTypes(
                std::move(input), bindings);
        }
    }
    return summary;
}

Summary applyClaimSummary(
    const Summary& callee,
    const std::vector<Summary>& inputs,
    const std::unordered_map<std::string, ResolvedType>*
        typeBindings) {
    Summary result;
    result.unknown = callee.unknown;
    result.claims = callee.claims;
    for (const auto& [path, byDepth] : callee.paramDeps) {
        for (size_t depth = 1; depth <= kMaxClaimDepth; ++depth) {
            std::map<std::tuple<std::string, size_t, int>, bool> deps;
            if (const auto at = byDepth.find(depth);
                at != byDepth.end()) {
                for (const auto& dep : at->second) {
                    deps[dep] = false;
                }
            }
            if (const auto all = byDepth.find(0);
                all != byDepth.end()) {
                for (const auto& dep : all->second) {
                    deps[dep] = true;
                }
            }
            for (const auto& [dep, wildcard] : deps) {
                const auto& [inputPath, input, delta] = dep;
                if (input >= inputs.size()) {
                    result.unknown = true;
                    continue;
                }
                const Summary& actual = inputs[input];
                const long shifted =
                    static_cast<long>(depth) + delta;
                if (shifted < 1 ||
                    shifted > static_cast<long>(kMaxClaimDepth)) {
                    continue;
                }
                if (actual.unknown) {
                    result.unknown = true;
                    continue;
                }
                // Every subpath of the input value flows
                // under the result path: an identity or
                // parameter forwarder of a Holder keeps
                // the field claim at ".f", not only the
                // whole-value claim at "".
                for (const auto& [actualPath, actualByDepth] :
                     actual.claims) {
                    std::string suffix;
                    if (actualPath == inputPath) {
                        suffix.clear();
                    } else if (pathHasPrefix(actualPath,
                                             inputPath)) {
                        suffix =
                            actualPath.substr(inputPath.size());
                    } else {
                        continue;
                    }
                    const auto depthIt = actualByDepth.find(
                        static_cast<size_t>(shifted));
                    if (depthIt != actualByDepth.end()) {
                        result.claims[path + suffix][depth].insert(
                            depthIt->second.begin(),
                            depthIt->second.end());
                    }
                }
                for (const auto& [actualPath, actualByDepth] :
                     actual.paramDeps) {
                    std::string suffix;
                    if (actualPath == inputPath) {
                        suffix.clear();
                    } else if (pathHasPrefix(actualPath,
                                             inputPath)) {
                        suffix =
                            actualPath.substr(inputPath.size());
                    } else {
                        continue;
                    }
                    std::set<std::tuple<std::string, size_t, int>>
                        actualDeps;
                    if (const auto at = actualByDepth.find(
                            static_cast<size_t>(shifted));
                        at != actualByDepth.end()) {
                        actualDeps.insert(at->second.begin(),
                                          at->second.end());
                    }
                    if (const auto all = actualByDepth.find(0);
                        all != actualByDepth.end()) {
                        actualDeps.insert(all->second.begin(),
                                          all->second.end());
                    }
                    for (const auto& [innerPath, inner,
                                      innerDelta] : actualDeps) {
                        result.paramDeps[path + suffix][depth]
                            .insert({innerPath, inner,
                                     delta + innerDelta});
                    }
                }
                for (DispatchTerm term : actual.dispatches) {
                    if (term.path == inputPath) {
                        term.path.clear();
                    } else if (pathHasPrefix(term.path,
                                             inputPath)) {
                        term.path =
                            term.path.substr(inputPath.size());
                    } else if (pathHasPrefix(inputPath,
                                             term.path)) {
                        term.resultPath +=
                            inputPath.substr(term.path.size());
                        term.path.clear();
                    } else {
                        continue;
                    }
                    if (wildcard) {
                        if (term.onlyDepth > 0) {
                            const long resultDepth =
                                static_cast<long>(term.onlyDepth) -
                                delta;
                            if (resultDepth < 1) {
                                continue;
                            }
                            term.onlyDepth =
                                static_cast<size_t>(resultDepth);
                        }
                    } else {
                        if (term.onlyDepth > 0 &&
                            term.onlyDepth !=
                                static_cast<size_t>(shifted)) {
                            continue;
                        }
                        term.onlyDepth = depth;
                    }
                    term.path = path + term.path;
                    term.depthDelta +=
                        static_cast<int>(depth) -
                        static_cast<int>(shifted);
                    addDispatch(result, std::move(term));
                }
            }
        }
    }
    for (DispatchTerm term : callee.dispatches) {
        for (Summary& input : term.inputs) {
            input = applyClaimSummary(input, inputs, typeBindings);
        }
        if (typeBindings) {
            term.receiverType =
                substituteType(term.receiverType, *typeBindings);
            for (ResolvedType& arg : term.contractArgs) {
                arg = substituteType(arg, *typeBindings);
            }
        }
        addDispatch(result, std::move(term));
    }
    return result;
}

} // namespace claw::frontend
