#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <limits>
#include <set>
#include <unordered_set>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;

namespace workspace_detail {

namespace {

// Borrow provenance of a value inside a defining body, in
// two parallel forms: the collapsed set of parameter
// indices (counting `self` as 0 for a method) the value may
// borrow from at the declaration's own type parameters,
// and the symbolic source expression the importer
// re-evaluates per instantiation. An empty known set is a
// static value borrowing no owner; `unknown` means the
// collapsed walk cannot prove the set and the caller must
// stay conservative. `exprKnown` false means no equation
// could be recorded (a closure capture, an unnameable
// source); the collapsed set alone then decides, exactly
// as before equations travelled.
struct Provenance {
    bool unknown = false;
    std::set<size_t> sources;
    // Static Pool roots this value may exclusively claim
    // (ViewSourceExpr::staticClaims), carried beside the
    // equation so the collapsed summary names them even
    // when no equation could be recorded.
    std::set<std::string> staticClaims;
    ViewSourceExpr expr;
    bool exprKnown = true;
};

Provenance joinProvenance(Provenance left, const Provenance& right) {
    left.unknown = left.unknown || right.unknown;
    left.sources.insert(right.sources.begin(), right.sources.end());
    left.staticClaims.insert(right.staticClaims.begin(),
                             right.staticClaims.end());
    if (left.exprKnown && right.exprKnown) {
        left.expr = unionViewSources(std::move(left.expr), right.expr);
    } else {
        left.exprKnown = false;
        left.expr = ViewSourceExpr{};
    }
    return left;
}

Provenance unknownProvenance() {
    Provenance value;
    value.unknown = true;
    value.exprKnown = false;
    return value;
}

// One tracked binding: its provenance plus its type pattern
// when the walk knows it. The pattern decides whose method
// a call resolves to and what dispatch term it records: a
// same-named method on an imported or generic receiver must
// never be proven from a local sibling's body, and a bound
// dispatch must name the contract that provided it.
struct EnvValue {
    Provenance prov;
    std::string typeHead;
    std::string elemHead;
    std::optional<ResolvedType> typePattern;
};

using ProvenanceEnv = std::unordered_map<std::string, EnvValue>;

void setEnvPattern(EnvValue& value,
                   std::optional<ResolvedType> pattern) {
    value.typePattern = pattern;
    if (pattern.has_value()) {
        value.typeHead = pattern->name;
        value.elemHead = pattern->params.empty()
            ? std::string{}
            : pattern->params.front().name;
    } else {
        value.typeHead.clear();
        value.elemHead.clear();
    }
}

// Builtin type names are case-insensitive on the surface;
// canonicalize so `vec[Int32]` and `Vec[Int32]` agree.
std::string canonicalHead(std::string name) {
    return canonicalTypeName(name);
}

ResolvedType stripPatternView(ResolvedType pattern) {
    pattern.viewKind.clear();
    pattern.viewScope.clear();
    if (pattern.category == TypeCategory::View) {
        pattern.category = TypeCategory::Owned;
    }
    return pattern;
}

bool patternCarriesBorrow(const ResolvedType& pattern) {
    return typeCarriesBorrow(pattern) || pattern.name == "Fn" ||
        !pattern.scopeName.empty() || !pattern.viewScope.empty();
}

// Syntactic body walk proving which parameters a carrier
// return may borrow from, so an exported signature can
// carry the exact may-set (`view_of` borrows its argument,
// a branch merge borrows both parameters, `label` borrows
// nothing) instead of the conservative signature derivation
// that keeps every borrow-typed input borrowed, plus the
// symbolic equation behind that set. Anything the walk
// cannot classify is `unknown` collapsed and falls back to
// the conservative derivation; it never guesses a source.
// In particular a method call is only proven from a sibling
// body when the receiver's nominal type is known to be
// that sibling's impl type, a bound dispatch records the
// contract identity that provided the method, and a
// builtin view constructor is only receiver-sourced when
// the receiver type is the builtin one; every other call
// joins all candidate owners, which is a complete equation
// for a safe callee (it may only return a borrow of a
// borrow-typed input or a static).
class BodyProvenance {
public:
    explicit BodyProvenance(const BorrowWalkContext& context)
        : context(context), statics(context.statics),
          staticPools(context.staticPools),
          methods(context.methods), functions(context.functions) {}

    struct ProveResult {
        std::optional<std::set<size_t>> sources;
        std::set<std::string> staticClaims;
        std::optional<ViewSourceExpr> expr;
    };

    ProveResult proveExported(const FnDecl& fn,
                              const std::string& selfType,
                              const FunctionSignature& signature) {
        Frame frame;
        frame.typeParams = signature.typeParams;
        frame.bounds = signature.bounds;
        frame.selfType = selfType;
        if (signature.receiverType.has_value()) {
            frame.selfPattern =
                stripPatternView(*signature.receiverType);
        }
        return prove(fn, frame, signature.paramTypes);
    }

    ProveResult proveSibling(const BorrowSibling& sibling) {
        Frame frame;
        frame.typeParams = sibling.typeParams;
        frame.bounds = sibling.bounds;
        frame.selfType = sibling.implType;
        if (sibling.receiverPattern.has_value()) {
            frame.selfPattern =
                stripPatternView(*sibling.receiverPattern);
        }
        return prove(*sibling.fn, frame, sibling.paramPatterns);
    }

private:
    struct Frame {
        std::vector<std::string> typeParams;
        std::vector<BoundInfo> bounds;
        std::string selfType;
        std::optional<ResolvedType> selfPattern;
    };

    const BorrowWalkContext& context;
    const std::unordered_set<std::string>& statics;
    const std::unordered_set<std::string>& staticPools;
    const BorrowSiblingRegistry& methods;
    const BorrowSiblingRegistry& functions;
    std::unordered_set<const FnDecl*> visiting;
    // Previous fixpoint iteration's set per declaration,
    // read when a recursive sibling call closes a cycle.
    std::unordered_map<const FnDecl*, std::set<size_t>> cycleCache;
    std::vector<Frame> frames;
    int provingDepth = 0;

    const Frame& currentFrame() const {
        static const Frame empty;
        return frames.empty() ? empty : frames.back();
    }

    // The proven return may-set plus its equation. A
    // recursive sibling contributes the previous
    // iteration's collapsed set (least fixpoint from
    // empty), so a parameter no base return can reach
    // stays out; the set is claimed only once an iteration
    // reproduces it. The equation needs no fixpoint: a
    // recursive term names the sibling by identity and the
    // importer's evaluator iterates it.
    ProveResult prove(const FnDecl& fn, const Frame& frame,
                      const std::vector<ResolvedType>& paramPatterns) {
        if (provingDepth > 0) {
            return compute(fn, frame, paramPatterns);
        }
        ++provingDepth;
        ProveResult result;
        for (int iteration = 0; iteration < 256; ++iteration) {
            visiting.clear();
            result = compute(fn, frame, paramPatterns);
            if (!result.sources.has_value()) {
                break;
            }
            const auto cached = cycleCache.find(&fn);
            if (cached != cycleCache.end() &&
                cached->second == *result.sources) {
                break;
            }
            cycleCache[&fn] = *result.sources;
            result.sources = std::nullopt; // not yet stable
        }
        --provingDepth;
        return result;
    }

    ProveResult compute(
        const FnDecl& fn, const Frame& frame,
        const std::vector<ResolvedType>& paramPatterns) {
        ProveResult result;
        if (!fn.body) {
            return result;
        }
        if (visiting.contains(&fn)) {
            const auto cached = cycleCache.find(&fn);
            result.sources = cached != cycleCache.end()
                ? std::optional<std::set<size_t>>(cached->second)
                : std::optional<std::set<size_t>>(std::set<size_t>{});
            return result;
        }
        visiting.insert(&fn);
        frames.push_back(frame);
        ProvenanceEnv env;
        size_t explicitIndex = 0;
        for (size_t i = 0; i < fn.params.size(); ++i) {
            EnvValue param;
            param.prov.sources.insert(i);
            param.prov.expr.params.insert(i);
            std::optional<ResolvedType> pattern;
            if (fn.params[i].isSelf) {
                pattern = frame.selfPattern;
                if (pattern.has_value() && fn.params[i].type &&
                    !fn.params[i].type->viewKind.empty()) {
                    pattern->viewKind = fn.params[i].type->viewKind;
                    pattern->category = TypeCategory::View;
                }
            } else if (explicitIndex < paramPatterns.size()) {
                pattern = paramPatterns[explicitIndex++];
            } else {
                ++explicitIndex;
                pattern = patternOf(fn.params[i].type.get());
            }
            setEnvPattern(param, pattern);
            env[fn.params[i].name] = param;
        }
        std::vector<Provenance> returns;
        const auto tail =
            processBlock(fn.body.get(), env, returns, frame.selfType);
        Provenance joined;
        for (const auto& value : returns) {
            joined = joinProvenance(joined, value);
        }
        if (tail.has_value()) {
            joined = joinProvenance(joined, *tail);
        } else if (returns.empty()) {
            frames.pop_back();
            visiting.erase(&fn);
            return result;
        }
        frames.pop_back();
        visiting.erase(&fn);
        if (!joined.unknown) {
            result.sources = joined.sources;
        }
        result.staticClaims = joined.staticClaims;
        if (joined.exprKnown && !joined.expr.unknown) {
            result.expr = joined.expr;
        }
        return result;
    }

    // Syntactic type pattern of a written type, in the
    // current frame: generic parameters stay generic, a
    // nominal name carries its identity, `Self` is the
    // receiver pattern.
    std::optional<ResolvedType> patternOf(const TypeNode* node) const {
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
        pattern.name = node->isTuple ? "Tuple"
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

    static bool matchPattern(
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
    std::vector<ResolvedType> inferTypeArgs(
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

public:
    // Complete conservative source indices of a callable:
    // every borrow-typed input (receiver counting as 0 when
    // the method has self), the fallback a term carries
    // when its equation cannot be evaluated narrower.
    static std::vector<size_t> conservativeSources(
        bool hasSelf,
        const std::optional<ResolvedType>& receiverPattern,
        const std::vector<ResolvedType>& paramPatterns) {
        std::vector<size_t> sources;
        const size_t offset = hasSelf ? 1 : 0;
        if (hasSelf &&
            (!receiverPattern.has_value() ||
             patternCarriesBorrow(*receiverPattern))) {
            sources.push_back(0);
        }
        for (size_t i = 0; i < paramPatterns.size(); ++i) {
            if (patternCarriesBorrow(paramPatterns[i])) {
                sources.push_back(offset + i);
            }
        }
        return sources;
    }

private:
    // One call term as provenance: collapsed sources map
    // the term's fixed set over the input provenances (an
    // unknown selected input makes the collapsed set
    // unknown, while the equation keeps the unknown input
    // placeholder so per-instantiation evaluation can still
    // prove it unselected).
    static Provenance termProvenance(
        ViewSourceExpr::CallTerm term,
        const std::vector<Provenance>& inputs,
        const std::set<std::string>& calleeClaims = {}) {
        Provenance result;
        result.staticClaims = calleeClaims;
        result.expr.staticClaims = calleeClaims;
        for (const size_t index : term.fixedSources) {
            if (index >= inputs.size()) {
                result.unknown = true;
                continue;
            }
            if (inputs[index].unknown) {
                result.unknown = true;
            }
            result.sources.insert(inputs[index].sources.begin(),
                                  inputs[index].sources.end());
        }
        for (const auto& input : inputs) {
            if (input.exprKnown) {
                term.inputs.push_back(input.expr);
            } else {
                ViewSourceExpr unknown;
                unknown.unknown = true;
                term.inputs.push_back(std::move(unknown));
            }
        }
        result.expr.calls.push_back(std::move(term));
        return result;
    }

    Provenance siblingTerm(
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
        return termProvenance(std::move(term), inputs,
                              proven.staticClaims);
    }

    Provenance importedTerm(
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
        return termProvenance(
            std::move(term), inputs,
            signature.viewReturnStaticClaims);
    }

    // Bound dispatch term: the contract identity and
    // arguments from the bound that provided the method,
    // the receiver pattern as written in this frame. The
    // collapsed set is the contract's conservative set;
    // only the importer's resolution to the one admitted
    // implementation may narrow it.
    Provenance dispatchTerm(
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
        return termProvenance(std::move(term), inputs);
    }

    // The bound providing `methodName` on generic receiver
    // `param`, first match in declaration order, mirroring
    // semantic analysis so the term names the same contract
    // instantiation the body was checked against.
    const BoundInfo* boundProviding(const std::string& param,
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

    static bool siblingHasSelf(const BorrowSibling& sibling) {
        return !sibling.fn->params.empty() &&
               sibling.fn->params.front().isSelf;
    }

    // Maps a sibling callable's proven collapsed may-set
    // back into this body's provenance (the multi-sibling
    // fallback, where no single identity can be named).
    Provenance mapSiblingSource(
        const BorrowSibling& sibling, bool isMethod,
        const Provenance& receiver,
        const std::vector<Provenance>& args) {
        const ProveResult proven = proveSibling(sibling);
        Provenance joined;
        joined.exprKnown = false;
        joined.staticClaims = proven.staticClaims;
        if (!proven.sources.has_value()) {
            joined = joinProvenance(joined, receiver);
            for (const auto& arg : args) {
                joined = joinProvenance(joined, arg);
            }
            joined.exprKnown = false;
            return joined;
        }
        for (const size_t source : *proven.sources) {
            if (isMethod && source == 0) {
                joined = joinProvenance(joined, receiver);
                continue;
            }
            const size_t argIndex = isMethod ? source - 1 : source;
            if (argIndex >= args.size()) {
                return unknownProvenance();
            }
            joined = joinProvenance(joined, args[argIndex]);
        }
        joined.exprKnown = false;
        return joined;
    }

    // Type pattern of an expression, when syntax alone
    // proves it. Nullopt means unknown: the caller must
    // stay conservative.
    std::optional<ResolvedType> inferTypePattern(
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
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            const auto found = env.find(ident->name);
            if (found != env.end()) {
                return found->second.typePattern;
            }
            if (ident->name == "None") {
                return plain("Maybe");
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
            return std::nullopt;
        }
        return std::nullopt;
    }

    std::optional<ResolvedType> dispatchReturnPattern(
        const BoundInfo& bound, const BorrowContract& contract,
        const std::string& methodName,
        const ResolvedType& receiverPattern) const {
        const auto methodIt = contract.methods.find(methodName);
        if (methodIt == contract.methods.end()) {
            return std::nullopt;
        }
        std::unordered_map<std::string, ResolvedType> bindings;
        bindings["Self"] = stripPatternView(receiverPattern);
        for (size_t i = 0;
             i < contract.typeParams.size() &&
             i < bound.contractArgs.size();
             ++i) {
            bindings[contract.typeParams[i]] = bound.contractArgs[i];
        }
        return substituteType(methodIt->second.returnPattern, bindings);
    }

    static void mergeEnv(ProvenanceEnv& base,
                         const ProvenanceEnv& branch) {
        for (const auto& [name, value] : branch) {
            const auto found = base.find(name);
            if (found == base.end()) {
                base[name] = value;
            } else {
                found->second.prov =
                    joinProvenance(found->second.prov, value.prov);
                const bool samePattern =
                    found->second.typePattern.has_value() &&
                    value.typePattern.has_value() &&
                    sameType(*found->second.typePattern,
                             *value.typePattern);
                if (!samePattern) {
                    setEnvPattern(found->second, std::nullopt);
                }
            }
        }
    }

    Provenance classify(const Expr* expr, ProvenanceEnv& env,
                        std::vector<Provenance>& returns,
                        const std::string& selfType) {
        if (!expr) {
            return unknownProvenance();
        }
        if (dynamic_cast<const StringExpr*>(expr) ||
            dynamic_cast<const FStringExpr*>(expr)) {
            return Provenance{};
        }
        if (dynamic_cast<const ClosureExpr*>(expr)) {
            // A closure body may assign a captured carrier when
            // called later; nothing it captures stays proven.
            for (auto& [name, value] : env) {
                (void)name;
                value.prov = unknownProvenance();
            }
            return unknownProvenance();
        }
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            const auto found = env.find(ident->name);
            if (found != env.end()) {
                return found->second.prov;
            }
            if (statics.contains(ident->name) || ident->name == "None") {
                // A static Pool named in a view exclusively
                // claims its root; a scalar/text static is
                // shared and borrows no owner.
                Provenance result;
                if (staticPools.contains(ident->name)) {
                    const std::string claim = nominalTypeIdentity(
                        context.moduleName, ident->name);
                    result.staticClaims.insert(claim);
                    result.expr.staticClaims.insert(claim);
                }
                return result;
            }
            return unknownProvenance();
        }
        if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            return classify(member->object.get(), env, returns, selfType);
        }
        if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
            const Provenance object =
                classify(index->object.get(), env, returns, selfType);
            classify(index->index.get(), env, returns, selfType);
            return object;
        }
        if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
            return classify(borrow->target.get(), env, returns, selfType);
        }
        if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            classify(ifExpr->condition.get(), env, returns, selfType);
            const ProvenanceEnv base = env;
            Provenance joined;
            bool any = false;
            bool tailMissing = false;
            for (const BlockStmt* branch :
                 {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
                if (!branch) {
                    continue;
                }
                ProvenanceEnv branchEnv = base;
                const auto tail =
                    processBlock(branch, branchEnv, returns, selfType);
                // Assignments to outer carriers inside the
                // branch survive it on that path; every branch
                // must be walked before the unknown verdict
                // (audit i26).
                mergeEnv(env, branchEnv);
                if (!tail.has_value()) {
                    tailMissing = true;
                    continue;
                }
                joined = joinProvenance(joined, *tail);
                any = true;
            }
            return any && !tailMissing ? joined
                                        : unknownProvenance();
        }
        if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
            const Provenance scrutinee =
                classify(pick->value.get(), env, returns, selfType);
            const auto scrutineePattern =
                inferTypePattern(pick->value.get(), env, selfType);
            const ProvenanceEnv base = env;
            Provenance joined;
            bool tailMissing = false;
            for (const auto& branch : pick->branches) {
                if (!branch.body) {
                    tailMissing = true;
                    continue;
                }
                ProvenanceEnv branchEnv = base;
                for (const auto& binding : branch.bindings) {
                    EnvValue bound;
                    bound.prov = scrutinee;
                    std::optional<ResolvedType> payload;
                    if (scrutineePattern.has_value() &&
                        !scrutineePattern->params.empty()) {
                        payload = scrutineePattern->params.front();
                    }
                    setEnvPattern(bound, payload);
                    branchEnv[binding] = bound;
                }
                const auto tail =
                    processBlock(branch.body.get(), branchEnv, returns,
                                 selfType);
                for (const auto& binding : branch.bindings) {
                    branchEnv.erase(binding);
                }
                mergeEnv(env, branchEnv);
                if (!tail.has_value()) {
                    tailMissing = true;
                    continue;
                }
                joined = joinProvenance(joined, *tail);
            }
            return pick->branches.empty() || tailMissing
                ? unknownProvenance()
                : joined;
        }
        if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            return classifyCall(call, env, returns, selfType);
        }
        if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
            Provenance joined;
            for (const auto& element : tuple->elements) {
                joined = joinProvenance(
                    joined, classify(element.get(), env, returns, selfType));
            }
            return joined;
        }
        if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
            Provenance joined;
            for (const auto& element : array->elements) {
                joined = joinProvenance(
                    joined, classify(element.get(), env, returns, selfType));
            }
            return joined;
        }
        if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
            Provenance joined;
            for (const auto& field : shape->fields) {
                joined = joinProvenance(
                    joined,
                    classify(field.value.get(), env, returns, selfType));
            }
            return joined;
        }
        if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
            return classifyBinary(binary, env, returns, selfType);
        }
        if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
            return classify(unary->operand.get(), env, returns, selfType);
        }
        return unknownProvenance();
    }

    Provenance classifyBinary(const BinaryExpr* binary,
                              ProvenanceEnv& env,
                              std::vector<Provenance>& returns,
                              const std::string& selfType) {
        Provenance left =
            classify(binary->left.get(), env, returns, selfType);
        if (binary->op == "and" || binary->op == "or") {
            // The right operand may not execute; its
            // assignments merge with the pre-operand state.
            ProvenanceEnv rightEnv = env;
            const Provenance right =
                classify(binary->right.get(), rightEnv, returns,
                         selfType);
            mergeEnv(env, rightEnv);
            return joinProvenance(left, right);
        }
        const Provenance right =
            classify(binary->right.get(), env, returns, selfType);
        const std::string methodName =
            binary->op == "+"   ? "add"
            : binary->op == "-" ? "sub"
            : binary->op == "*" ? "mul"
            : binary->op == "/" ? "div"
                                : "";
        if (!methodName.empty()) {
            // An operator is an implicit method call: record
            // the same term the explicit call records, so a
            // bound operator's subset narrows per
            // instantiation instead of joining both operands
            // forever.
            const auto leftPattern =
                inferTypePattern(binary->left.get(), env, selfType);
            const auto rightPattern =
                inferTypePattern(binary->right.get(), env, selfType);
            if (leftPattern.has_value() && leftPattern->isGeneric) {
                const BorrowContract* contract = nullptr;
                if (const BoundInfo* bound = boundProviding(
                        leftPattern->name, methodName, contract)) {
                    return dispatchTerm(*bound, *contract, methodName,
                                        *leftPattern, left, {right});
                }
            } else if (leftPattern.has_value()) {
                const auto siblings =
                    methods.find(leftPattern->name + "." + methodName);
                if (siblings != methods.end() &&
                    siblings->second.size() == 1) {
                    return siblingTerm(
                        siblings->second.front(), true, left, {right},
                        leftPattern, {rightPattern}, nullptr);
                }
                if (const auto* imported = importedMethod(
                        *leftPattern, methodName)) {
                    return importedTerm(*imported, true, left, {right},
                                        leftPattern, {rightPattern},
                                        nullptr);
                }
            }
        }
        return joinProvenance(left, right);
    }

    // The one imported method matching this receiver
    // pattern and name, by nominal identity when both sides
    // carry one. Nullptr when none or several distinct
    // declarations match: the walk then joins candidates.
    const FunctionSignature* importedMethod(
        const ResolvedType& receiverPattern,
        const std::string& methodName) const {
        const FunctionSignature* found = nullptr;
        for (const auto& signature : context.importedMethods) {
            if (!signature.receiverType.has_value() ||
                signature.identity.empty()) {
                continue;
            }
            const size_t dot = signature.identity.rfind('.');
            if (dot == std::string::npos ||
                signature.identity.substr(dot + 1) != methodName) {
                continue;
            }
            const ResolvedType& pattern = *signature.receiverType;
            const bool matches =
                !pattern.nominalIdentity.empty() &&
                        !receiverPattern.nominalIdentity.empty()
                    ? pattern.nominalIdentity ==
                          receiverPattern.nominalIdentity
                    : canonicalHead(pattern.name) ==
                          canonicalHead(receiverPattern.name);
            if (!matches) {
                continue;
            }
            if (found && found->identity != signature.identity) {
                return nullptr;
            }
            found = &signature;
        }
        return found;
    }

    Provenance classifyCall(const CallExpr* call, ProvenanceEnv& env,
                            std::vector<Provenance>& returns,
                            const std::string& selfType) {
        if (const auto* callee =
                dynamic_cast<const IdentExpr*>(call->callee.get())) {
            if ((callee->name == "Some" || callee->name == "Ok") &&
                call->args.size() == 1) {
                return classify(call->args.front().get(), env, returns,
                                selfType);
            }
            if (callee->name == "Fail") {
                for (const auto& arg : call->args) {
                    classify(arg.get(), env, returns, selfType);
                }
                return Provenance{};
            }
            if (env.contains(callee->name)) {
                for (const auto& arg : call->args) {
                    classify(arg.get(), env, returns, selfType);
                }
                return unknownProvenance(); // closure captures
            }
        }
        std::vector<Provenance> args;
        std::vector<std::optional<ResolvedType>> argPatterns;
        for (const auto& arg : call->args) {
            args.push_back(classify(arg.get(), env, returns, selfType));
            argPatterns.push_back(
                inferTypePattern(arg.get(), env, selfType));
            // A `ref mut` carrier argument may be retargeted by
            // the callee; it proves nothing afterwards.
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(arg.get());
                borrow && borrow->isMutable) {
                if (const auto* target =
                        dynamic_cast<const IdentExpr*>(borrow->target.get());
                    target && env.contains(target->name)) {
                    env[target->name].prov = unknownProvenance();
                }
            }
        }
        if (const auto* callee =
                dynamic_cast<const IdentExpr*>(call->callee.get())) {
            const auto siblings = functions.find(callee->name);
            if (siblings != functions.end()) {
                if (siblings->second.size() == 1) {
                    return siblingTerm(siblings->second.front(), false,
                                       Provenance{}, args, std::nullopt,
                                       argPatterns, &call->typeArgs);
                }
                Provenance joined;
                for (const BorrowSibling& sibling : siblings->second) {
                    joined = joinProvenance(
                        joined,
                        mapSiblingSource(sibling, false, Provenance{},
                                         args));
                }
                joined.exprKnown = false;
                return joined;
            }
            const auto imported =
                context.importedFunctions.find(callee->name);
            if (imported != context.importedFunctions.end() &&
                !imported->second.identity.empty()) {
                return importedTerm(imported->second, false,
                                    Provenance{}, args, std::nullopt,
                                    argPatterns, &call->typeArgs);
            }
            // Any other call may hand back a borrow of any
            // argument, so the result's provenance joins them:
            // a complete equation for a safe callee.
            Provenance joined;
            for (const auto& arg : args) {
                joined = joinProvenance(joined, arg);
            }
            return joined;
        }
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get())) {
            const auto* objectIdent =
                dynamic_cast<const IdentExpr*>(member->object.get());
            // `pool.take()` on a static Pool claims the
            // exclusive root, so a downgraded return still
            // guards it at the importer.
            if (objectIdent && member->member == "take" &&
                !env.contains(objectIdent->name) &&
                staticPools.contains(objectIdent->name)) {
                Provenance result;
                const std::string claim = nominalTypeIdentity(
                    context.moduleName, objectIdent->name);
                result.staticClaims.insert(claim);
                result.expr.staticClaims.insert(claim);
                return result;
            }
            // Module-qualified imported function:
            // `lib.grab(...)` forwards to the exported
            // declaration whose equation travels with it.
            if (objectIdent && !env.contains(objectIdent->name)) {
                const auto moduleIt =
                    context.moduleFunctions.find(objectIdent->name);
                if (moduleIt != context.moduleFunctions.end()) {
                    const auto fnIt =
                        moduleIt->second.find(member->member);
                    if (fnIt != moduleIt->second.end() &&
                        !fnIt->second.identity.empty()) {
                        return importedTerm(
                            fnIt->second, false, Provenance{}, args,
                            std::nullopt, argPatterns, &call->typeArgs);
                    }
                }
            }
            const bool objectIsValue =
                !objectIdent || env.contains(objectIdent->name) ||
                statics.contains(objectIdent->name);
            const Provenance receiver = objectIsValue
                ? classify(member->object.get(), env, returns, selfType)
                : Provenance{};
            std::optional<ResolvedType> receiverPattern =
                objectIsValue
                    ? inferTypePattern(member->object.get(), env,
                                       selfType)
                    : std::nullopt;
            if (!objectIsValue && objectIdent) {
                // A type-name receiver: a static associated
                // call (`Holder.make(...)`, `T.make(...)`
                // through a bound). The pattern is the named
                // type, generic when it names a frame
                // parameter.
                ResolvedType pattern;
                pattern.name = canonicalHead(objectIdent->name);
                pattern.category = TypeCategory::Owned;
                const Frame& frame = currentFrame();
                pattern.isGeneric =
                    std::find(frame.typeParams.begin(),
                              frame.typeParams.end(),
                              objectIdent->name) !=
                    frame.typeParams.end();
                const auto identity =
                    context.typeIdentities.find(objectIdent->name);
                if (identity != context.typeIdentities.end() &&
                    !pattern.isGeneric) {
                    pattern.nominalIdentity = identity->second;
                }
                for (const auto& arg : member->typeArgs) {
                    if (const auto inner = patternOf(arg.get())) {
                        pattern.params.push_back(
                            stripPatternView(*inner));
                    }
                }
                receiverPattern = pattern;
            }
            const std::string receiverType = receiverPattern.has_value()
                ? receiverPattern->name
                : std::string{};
            // Bound dispatch on a generic receiver (value or
            // static): record the contract term. Only a
            // receiver of the sibling's own impl type may be
            // proven from that sibling's body instead.
            if (receiverPattern.has_value() &&
                receiverPattern->isGeneric) {
                const BorrowContract* contract = nullptr;
                if (const BoundInfo* bound = boundProviding(
                        receiverPattern->name, member->member,
                        contract)) {
                    return dispatchTerm(*bound, *contract,
                                        member->member,
                                        *receiverPattern, receiver,
                                        args);
                }
            }
            const auto siblings =
                methods.find(receiverType + "." + member->member);
            if (!receiverType.empty() && siblings != methods.end()) {
                if (siblings->second.size() == 1) {
                    const BorrowSibling& sibling =
                        siblings->second.front();
                    return siblingTerm(
                        sibling,
                        objectIsValue && siblingHasSelf(sibling),
                        receiver, args, receiverPattern, argPatterns,
                        &member->typeArgs);
                }
                Provenance joined;
                for (const BorrowSibling& sibling : siblings->second) {
                    joined = joinProvenance(
                        joined,
                        mapSiblingSource(
                            sibling,
                            objectIsValue && siblingHasSelf(sibling),
                            receiver, args));
                }
                joined.exprKnown = false;
                return joined;
            }
            if (receiverPattern.has_value() &&
                !receiverPattern->isGeneric) {
                if (const auto* imported =
                        importedMethod(*receiverPattern,
                                       member->member)) {
                    return importedTerm(
                        *imported,
                        objectIsValue &&
                            imported->receiverType.has_value(),
                        receiver, args, receiverPattern, argPatterns,
                        &member->typeArgs);
                }
            }
            // Builtin view constructors borrow the receiver
            // only, and only on the builtin receiver type; a
            // user method spelled `span`/`get`/`as_str` on any
            // other type may borrow an argument instead.
            const bool builtinReceiver =
                (member->member == "span" ||
                 member->member == "try_span")
                    ? (receiverType == "Vec" || receiverType == "Array" ||
                       receiverType == "String" || receiverType == "Str")
                : member->member == "as_str"
                    ? (receiverType == "String" || receiverType == "Str")
                : (member->member == "get" ||
                   member->member == "get_mut" ||
                   member->member == "try_get" ||
                   member->member == "try_get_mut")
                    ? (receiverType == "Arena" || receiverType == "Pool" ||
                       receiverType == "Vec" || receiverType == "Array" ||
                       receiverType == "Span" ||
                       // Map.get/get_mut borrow the stored value
                       // from the receiver only; the `ref K`
                       // argument is read for the lookup and is
                       // not a source of the returned borrow.
                       receiverType == "Map")
                    : false;
            if (builtinReceiver && objectIsValue) {
                return receiver;
            }
            Provenance joined = receiver;
            for (const auto& arg : args) {
                joined = joinProvenance(joined, arg);
            }
            return joined;
        }
        return unknownProvenance();
    }

    // Processes one block, appending explicit returns, and
    // yields the tail expression's provenance (the implicit
    // return) computed before block-local bindings go out of
    // scope. Bindings made in this block are restored on exit
    // so a shadow cannot rewrite an outer variable's source;
    // assignments to outer variables persist.
    std::optional<Provenance> processBlock(const BlockStmt* block,
                                           ProvenanceEnv& env,
                                           std::vector<Provenance>& returns,
                                           const std::string& selfType) {
        if (!block) {
            return std::nullopt;
        }
        const ProvenanceEnv snapshot = env;
        std::unordered_set<std::string> boundHere;
        std::optional<Provenance> tail;
        for (size_t i = 0; i < block->statements.size(); ++i) {
            const Stmt* stmt = block->statements[i].get();
            const bool isLast = i + 1 == block->statements.size();
            if (const auto* bind = dynamic_cast<const BindingStmt*>(stmt)) {
                boundHere.insert(bind->name);
                EnvValue value;
                value.prov = bind->value && !bind->tuplePattern
                    ? classify(bind->value.get(), env, returns, selfType)
                    : unknownProvenance();
                std::optional<ResolvedType> pattern =
                    bind->type
                        ? patternOf(bind->type.get())
                        : (bind->value
                               ? inferTypePattern(bind->value.get(), env,
                                                  selfType)
                               : std::nullopt);
                // An owned local owner is not a static source:
                // forwarding it to a callee that may return a
                // borrow of it must poison the equation input,
                // exactly as semantic analysis records a local
                // variable's provenance unknown. The collapsed
                // set stays empty (it borrows no parameter);
                // only the equation input is unknown, so a
                // resolved non-source local stays legal.
                if (bind->value && pattern.has_value() &&
                    !patternCarriesBorrow(*pattern) &&
                    value.prov.sources.empty() &&
                    value.prov.staticClaims.empty() &&
                    !value.prov.unknown && value.prov.exprKnown) {
                    value.prov.expr = ViewSourceExpr{};
                    value.prov.expr.unknown = true;
                }
                setEnvPattern(value, pattern);
                env[bind->name] = value;
            } else if (const auto* tryStmt =
                           dynamic_cast<const TryStmt*>(stmt)) {
                boundHere.insert(tryStmt->name);
                EnvValue value;
                value.prov =
                    classify(tryStmt->expr.get(), env, returns, selfType);
                std::optional<ResolvedType> pattern =
                    tryStmt->type
                        ? patternOf(tryStmt->type.get())
                        : std::nullopt;
                if (!pattern.has_value()) {
                    const auto exprPattern = inferTypePattern(
                        tryStmt->expr.get(), env, selfType);
                    if (exprPattern.has_value() &&
                        !exprPattern->params.empty()) {
                        pattern = exprPattern->params.front();
                    }
                }
                setEnvPattern(value, pattern);
                env[tryStmt->name] = value;
                if (tryStmt->failBlock) {
                    ProvenanceEnv failEnv = env;
                    processBlock(tryStmt->failBlock.get(), failEnv, returns,
                                 selfType);
                    mergeEnv(env, failEnv);
                }
            } else if (const auto* assign =
                           dynamic_cast<const AssignStmt*>(stmt)) {
                const Provenance value =
                    classify(assign->value.get(), env, returns, selfType);
                if (const auto* target =
                        dynamic_cast<const IdentExpr*>(assign->target.get())) {
                    const bool knownTarget = env.contains(target->name);
                    EnvValue& slot = env[target->name];
                    slot.prov = assign->op == "="
                        ? value
                        : knownTarget
                            ? joinProvenance(slot.prov, value)
                            : unknownProvenance();
                    if (assign->op == "=") {
                        if (const auto pattern = inferTypePattern(
                                assign->value.get(), env, selfType)) {
                            setEnvPattern(slot, pattern);
                        }
                    }
                } else {
                    // A field/index write may replace what a
                    // later view of the root borrows from.
                    const Expr* root = assign->target.get();
                    while (true) {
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
                    if (const auto* rootIdent =
                            dynamic_cast<const IdentExpr*>(root)) {
                        if (env.contains(rootIdent->name)) {
                            env[rootIdent->name].prov =
                                unknownProvenance();
                        }
                    }
                }
            } else if (const auto* ret =
                           dynamic_cast<const ReturnStmt*>(stmt)) {
                returns.push_back(ret->value
                    ? classify(ret->value.get(), env, returns, selfType)
                    : Provenance{});
            } else if (const auto* ifStmt =
                           dynamic_cast<const IfStmt*>(stmt)) {
                classify(ifStmt->condition.get(), env, returns, selfType);
                const ProvenanceEnv base = env;
                ProvenanceEnv thenEnv = base;
                processBlock(ifStmt->thenBlock.get(), thenEnv, returns,
                             selfType);
                mergeEnv(env, thenEnv);
                if (ifStmt->elseBlock) {
                    ProvenanceEnv elseEnv = base;
                    processBlock(ifStmt->elseBlock.get(), elseEnv, returns,
                                 selfType);
                    mergeEnv(env, elseEnv);
                }
            } else if (const auto* loop =
                           dynamic_cast<const LoopStmt*>(stmt)) {
                if (loop->condition) {
                    classify(loop->condition.get(), env, returns, selfType);
                }
                // Two passes so a source assigned late in the
                // body is visible to a return early in the
                // next iteration.
                for (int pass = 0; pass < 2; ++pass) {
                    ProvenanceEnv bodyEnv = env;
                    processBlock(loop->body.get(), bodyEnv, returns,
                                 selfType);
                    mergeEnv(env, bodyEnv);
                }
            } else if (const auto* scan =
                           dynamic_cast<const ScanStmt*>(stmt)) {
                const Provenance item =
                    classify(scan->iterable.get(), env, returns, selfType);
                const auto iterablePattern =
                    inferTypePattern(scan->iterable.get(), env, selfType);
                for (int pass = 0; pass < 2; ++pass) {
                    ProvenanceEnv bodyEnv = env;
                    EnvValue itemValue;
                    itemValue.prov = item;
                    std::optional<ResolvedType> elem;
                    if (iterablePattern.has_value() &&
                        !iterablePattern->params.empty()) {
                        elem = iterablePattern->params.front();
                    }
                    setEnvPattern(itemValue, elem);
                    bodyEnv[scan->itemName] = itemValue;
                    if (!scan->indexName.empty()) {
                        bodyEnv[scan->indexName] = EnvValue{};
                    }
                    processBlock(scan->body.get(), bodyEnv, returns,
                                 selfType);
                    bodyEnv.erase(scan->itemName);
                    bodyEnv.erase(scan->indexName);
                    mergeEnv(env, bodyEnv);
                }
            } else if (const auto* pick =
                           dynamic_cast<const PickStmt*>(stmt)) {
                const Provenance scrutinee =
                    classify(pick->value.get(), env, returns, selfType);
                const auto scrutineePattern =
                    inferTypePattern(pick->value.get(), env, selfType);
                const ProvenanceEnv base = env;
                for (const auto& branch : pick->branches) {
                    ProvenanceEnv branchEnv = base;
                    for (const auto& binding : branch.bindings) {
                        EnvValue bound;
                        bound.prov = scrutinee;
                        std::optional<ResolvedType> payload;
                        if (scrutineePattern.has_value() &&
                            !scrutineePattern->params.empty()) {
                            payload =
                                scrutineePattern->params.front();
                        }
                        setEnvPattern(bound, payload);
                        branchEnv[binding] = bound;
                    }
                    processBlock(branch.body.get(), branchEnv, returns,
                                 selfType);
                    for (const auto& binding : branch.bindings) {
                        branchEnv.erase(binding);
                    }
                    mergeEnv(env, branchEnv);
                }
            } else if (const auto* scope =
                           dynamic_cast<const ScopeStmt*>(stmt)) {
                processBlock(scope->body.get(), env, returns, selfType);
            } else if (dynamic_cast<const RawStmt*>(stmt)) {
                // Raw code may retarget any carrier it can name.
                for (auto& [name, value] : env) {
                    (void)name;
                    value.prov = unknownProvenance();
                }
                returns.push_back(unknownProvenance());
            } else if (const auto* exprStmt =
                           dynamic_cast<const ExprStmt*>(stmt)) {
                const Provenance value =
                    classify(exprStmt->expr.get(), env, returns, selfType);
                if (isLast) {
                    tail = value;
                }
            } else if (const auto* nested =
                           dynamic_cast<const BlockStmt*>(stmt)) {
                processBlock(nested, env, returns, selfType);
            }
        }
        for (auto it = env.begin(); it != env.end();) {
            if (!snapshot.contains(it->first) ||
                boundHere.contains(it->first)) {
                const auto saved = snapshot.find(it->first);
                if (saved == snapshot.end()) {
                    it = env.erase(it);
                    continue;
                }
                it->second = saved->second;
            }
            ++it;
        }
        return tail;
    }
};

} // namespace

// The export summary is built from the defining module's AST,
// before its bodies are analyzed, so it cannot copy the
// body-proven borrow source local semantic analysis derives.
// Leaving it unset made a borrowed result of a cross-module
// method ownerless at the call site: the caller could mutate
// or replace the receiver while the view was live
// (use-after-free, borrow re-audit 2026-12-24). Walk the body
// syntactically for the exact source first; only when that
// cannot prove one source fall back to the conservative
// signature derivation, which keeps every candidate owner
// borrowed at the call site. The symbolic equation rides
// along whenever recorded, with the sibling equations it
// references, so the importer narrows per instantiation
// even when the collapsed set stays conservative here (a
// generic forward through a bound dispatch).
void deriveExportedViewReturnSource(
    FunctionSignature& signature, const FnDecl* fn,
    const std::string& selfType,
    const BorrowWalkContext& context) {
    if (!typeCarriesBorrow(signature.returnType) ||
        signature.hasViewReturnSourceSummary()) {
        return;
    }
    if (fn && fn->body) {
        BodyProvenance walk(context);
        const auto proven =
            walk.proveExported(*fn, selfType, signature);
        signature.viewReturnStaticClaims = proven.staticClaims;
        if (proven.sources.has_value()) {
            signature.setViewReturnSources(*proven.sources, true);
        } else {
            deriveConservativeViewReturnSource(signature);
        }
        if (proven.expr.has_value()) {
            signature.viewReturnSourceExpr = *proven.expr;
            // Collect the equations of every sibling/imported
            // declaration the equation references, recursively:
            // a private generic helper is not nameable by the
            // importer, so its equation travels in the registry
            // keyed by identity. An identity naming two
            // different equations (an inherent and a contract
            // method sharing `Type.method`) is dropped rather
            // than guessed; evaluation then keeps the term's
            // conservative set.
            std::unordered_set<std::string> ambiguous;
            const std::function<void(const ViewSourceExpr&)>
                collect = [&](const ViewSourceExpr& expr) {
                for (const auto& term : expr.calls) {
                    for (const auto& input : term.inputs) {
                        collect(input);
                    }
                    if (term.calleeIdentity.empty() ||
                        ambiguous.contains(term.calleeIdentity)) {
                        continue;
                    }
                    const BorrowSibling* sibling = nullptr;
                    for (const auto& [name, siblings] :
                         context.functions) {
                        (void)name;
                        for (const auto& candidate : siblings) {
                            if (candidate.identity ==
                                term.calleeIdentity) {
                                if (sibling &&
                                    sibling->fn != candidate.fn) {
                                    ambiguous.insert(
                                        term.calleeIdentity);
                                    signature
                                        .viewReturnCalleeEquations
                                        .erase(term.calleeIdentity);
                                    sibling = nullptr;
                                } else {
                                    sibling = &candidate;
                                }
                            }
                        }
                    }
                    for (const auto& [name, siblings] :
                         context.methods) {
                        (void)name;
                        for (const auto& candidate : siblings) {
                            if (candidate.identity ==
                                term.calleeIdentity) {
                                if (sibling &&
                                    sibling->fn != candidate.fn) {
                                    ambiguous.insert(
                                        term.calleeIdentity);
                                    signature
                                        .viewReturnCalleeEquations
                                        .erase(term.calleeIdentity);
                                    sibling = nullptr;
                                } else {
                                    sibling = &candidate;
                                }
                            }
                        }
                    }
                    if (ambiguous.contains(term.calleeIdentity)) {
                        continue;
                    }
                    if (sibling) {
                        if (signature.viewReturnCalleeEquations
                                .contains(term.calleeIdentity)) {
                            continue;
                        }
                        BodyProvenance siblingWalk(context);
                        const auto siblingProven =
                            siblingWalk.proveSibling(*sibling);
                        if (!siblingProven.expr.has_value()) {
                            continue;
                        }
                        ViewReturnEquationInfo info;
                        info.typeParams = sibling->typeParams;
                        info.bounds = sibling->bounds;
                        info.sources = *siblingProven.expr;
                        if (siblingProven.sources.has_value()) {
                            info.fallbackSources.assign(
                                siblingProven.sources->begin(),
                                siblingProven.sources->end());
                        } else {
                            info.fallbackSources =
                                BodyProvenance::conservativeSources(
                                    !sibling->fn->params.empty() &&
                                        sibling->fn->params.front()
                                            .isSelf,
                                    sibling->receiverPattern,
                                    sibling->paramPatterns);
                        }
                        signature.viewReturnCalleeEquations
                            [term.calleeIdentity] = info;
                        collect(info.sources);
                        continue;
                    }
                    // Imported callee: its equation and registry
                    // travel too, since the importer of this
                    // module may not import that declaration.
                    const FunctionSignature* imported = nullptr;
                    for (const auto& [name, candidate] :
                         context.importedFunctions) {
                        (void)name;
                        if (candidate.identity ==
                            term.calleeIdentity) {
                            imported = &candidate;
                        }
                    }
                    for (const auto& candidate :
                         context.importedMethods) {
                        if (candidate.identity ==
                            term.calleeIdentity) {
                            imported = &candidate;
                        }
                    }
                    for (const auto& [alias, items] :
                         context.moduleFunctions) {
                        (void)alias;
                        for (const auto& [name, candidate] : items) {
                            (void)name;
                            if (candidate.identity ==
                                term.calleeIdentity) {
                                imported = &candidate;
                            }
                        }
                    }
                    if (imported &&
                        imported->viewReturnSourceExpr.has_value() &&
                        !signature.viewReturnCalleeEquations.contains(
                            term.calleeIdentity)) {
                        ViewReturnEquationInfo info;
                        info.typeParams = imported->typeParams;
                        info.bounds = imported->bounds;
                        info.sources =
                            *imported->viewReturnSourceExpr;
                        const auto sources =
                            imported->viewReturnSources();
                        info.fallbackSources.assign(sources.begin(),
                                                    sources.end());
                        signature.viewReturnCalleeEquations
                            [term.calleeIdentity] = info;
                        for (const auto& [key, entry] :
                             imported->viewReturnCalleeEquations) {
                            signature.viewReturnCalleeEquations
                                .emplace(key, entry);
                        }
                        collect(info.sources);
                    }
                }
            };
            collect(*proven.expr);
        }
        return;
    }
    deriveConservativeViewReturnSource(signature);
}

} // namespace workspace_detail

} // namespace claw::workspace
