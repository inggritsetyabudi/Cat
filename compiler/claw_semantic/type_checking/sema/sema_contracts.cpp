#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

// Contract machinery for the final decisions of 2026-12-19
// (PRD section 22 points 1-3):
//
//   1. Generic functions `fn f[T](...) with T: Contract`, checked
//      against their bounds at the definition and monomorphized at
//      each call site (call handling lives in sema_calls.cpp).
//   2. Generic `implements` blocks with the orphan rule (the
//      contract or the type must be local), overlap between two
//      implementations of one (type, contract) pair rejected at the
//      definition, and no specialization.
//   3. `Show`/`Default` as ordinary stdlib contracts that can be
//      `@derive`d with every field checked; `Send`/`Sync` derived
//      automatically from a type's contents, never written by hand
//      (`Id[T]` unconditionally, `Arena[T]`/`Pool[T, N]` following
//      `T`). Threading runtime stays after v1.
//
// Diagnostics are English and never mention lifetimes: a missing
// bound is reported as the contract the type does not implement,
// with the tutor hint that fixes it.

namespace claw::frontend {

using namespace sema_detail;

namespace sema_detail {

bool isBuiltinContractName(const std::string& name) {
    const std::string canonical = canonicalTypeName(name);
    return canonical == "Show" || canonical == "Default" ||
           canonical == "Hash" || canonical == "Equal" ||
           canonical == "Send" || canonical == "Sync" ||
           canonical == "Drop";
}

// Builtin `Hash`/`Equal` types (ratified design decision, 2026-12-24): the integer
// types, USize, Bool, Char, text and Unit (one fixed constant
// hash, equality always true -- the only Unit value equals
// itself, so Set[Unit] holds at most one element and
// Map[Unit, V] exactly one key). Float is excluded by
// design: NaN is not equal to itself and -0.0 equals 0.0, so no
// float hash can honour "equal keys hash equally" without a
// chosen bit-pattern policy the language does not invent.
bool isBuiltinHashEqualType(const std::string& name) {
    static const std::unordered_set<std::string> types = {
        "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
        "Str", "String", "Unit"};
    return types.contains(name);
}

std::string hashEqualTutorHint(const ResolvedType& type,
                               const std::string& contract) {
    if (type.name == "Float32" || type.name == "Float64" ||
        type.name == "Float128") {
        return " Hint: `" + type.name + "` has no `" + contract +
               "` by design: NaN is not equal to itself and -0.0 "
               "equals 0.0, so equal float keys could hash "
               "differently. Use an integer or text key, or wrap "
               "the float in your own shape and implement `Hash` "
               "and `Equal` by hand with the bit pattern you mean.";
    }
    if (type.isGeneric) {
        return " Hint: add the bound to the enclosing declaration, "
               "for example `with " + type.name + ": Hash` and "
               "`with " + type.name +
               ": Equal`, so the definition is checked against it.";
    }
    if (type.name == "Fn") {
        // Final by design (ratified 2026-12-27), not a
        // missing user implementation and not staged: a
        // closure is never a key, so neither code identity
        // nor environment identity is ever the key identity,
        // and neither `@derive` nor a hand-written
        // `implements` can change that -- the type and the
        // contract are both builtin, so the orphan rule
        // rejects the block. Identity is the programmer's
        // explicit choice: an id field on a wrapper shape,
        // or an id key with the closure as the value.
        return " Hint: a closure is never a key by design: "
               "it has no `" + contract +
               "`, so `Set[fn(...)]` and `Map[fn(...), V]` "
               "are rejected. Give the closure an explicit "
               "identity instead: wrap it in your own shape "
               "with an `id` field and implement `Hash` and "
               "`Equal` by hand on that field only, or key a "
               "`Map` by that id (`Map[Int32, fn(...)]`) and "
               "keep the closures as values.";
    }
    // Builtin composite/collection types carry no Hash/Equal of
    // their own and cannot derive one: the tutor must not send the
    // user to `@derive` on a type they do not define.
    static const std::unordered_set<std::string> builtinComposite = {
        "Vec", "Set", "Map", "Queue", "Array", "Tuple", "Maybe",
        "Result", "Range", "Arena", "Pool", "Id", "Anchor", "Span",
        "OwnedCStr", "CStr", "Bytes", "MutBytes", "ForeignFn"};
    if (builtinComposite.contains(type.name)) {
        return " Hint: builtin `" + type.describeDiagnostic() +
               "` has no `Hash`/`Equal` of its own. Use an integer, "
               "`Bool`, `Char` or text key, or wrap the value in "
               "your own shape with `@derive(Hash, Equal)` (every "
               "field must implement both) and key on that shape.";
    }
    return " Hint: add `@derive(Hash, Equal)` to '" + type.name +
           "' (a shape derives both field by field when every "
           "field implements them; a choice derives neither), or "
           "write `implements " + type.describeDiagnostic() + " with " +
           contract + " { ... }` by hand in the module that "
           "defines '" + type.name + "'.";
}

std::string builtinNoShowDefaultHint(const ResolvedType& type,
                                     const std::string& contract) {
    if (contract == "Show" &&
        (type.name == "Set" || type.name == "Map" ||
         type.name == "Queue")) {
        // No text form for these containers is decided yet, so
        // `Show` is staged and rejected here in `check` (never
        // left to a backend admission rejection). Neither
        // `@derive` nor a hand-written `implements` can fix it:
        // type and contract are both builtin, so the orphan
        // rule rejects the block. The tutor names the surface
        // that exists today: `len()` and `scan`.
        if (type.name == "Map") {
            return " Hint: '" + type.describeDiagnostic() +
                   "' does not implement `Show` yet: no text "
                   "form for a `Map` is decided, so the "
                   "container itself is not shown. Show its "
                   "size with `len()`, or walk it with "
                   "`scan entry over value { ... }` and show "
                   "`entry.0` and `entry.1` instead.";
        }
        return " Hint: '" + type.describeDiagnostic() +
               "' does not implement `Show` yet: no text form "
               "for a `" + type.name +
               "` is decided, so the container itself is not "
               "shown. Show its size with `len()`, or walk it "
               "with `scan item over value { ... }` and show "
               "each element instead.";
    }
    if (contract == "Show" &&
        (type.name == "Vec" || type.name == "Array" ||
         type.name == "Span" || type.name == "Range" ||
         type.name == "Maybe" || type.name == "Result" ||
         type.name == "Tuple" || type.name == "Anchor")) {
        // A showing container over a non-showing element
        // (`Vec[Set[Int32]]`, `Maybe[Map[K, V]]`): name the
        // nested blocker and its tutor, never `@derive(Show)`
        // on the builtin container, which the orphan rule
        // would reject. `Array[T, N]` recurses on `T` only;
        // the length parameter is not a shown value.
        const size_t count =
            type.name == "Array" ? std::min<size_t>(1, type.params.size())
                                 : type.params.size();
        for (size_t i = 0; i < count; ++i) {
            const std::string nested =
                builtinNoShowDefaultHint(type.params[i], contract);
            if (!nested.empty()) {
                return nested;
            }
        }
    }
    if (type.name == "Anchor") {
        // Anchor shows as its construction only when the payload
        // shows, and has no Default at all; neither is fixed by
        // an `implements` block the orphan rule would reject.
        if (contract == "Show") {
            return " Hint: `Anchor[T]` shows as "
                   "`Anchor.new(payload)` only when the payload "
                   "implements `Show`; give the payload type "
                   "`Show`, wrap the value in your own shape, or "
                   "show the payload obtained through `get` "
                   "instead.";
        }
        return " Hint: `Anchor[T]` has no `Default`, so no "
               "payload is chosen for you; construct "
               "`Anchor.new(payload)` explicitly, or wrap the "
               "value in your own shape and implement `Default` "
               "for the wrapper.";
    }
    if (type.name != "Id" && type.name != "Arena" &&
        type.name != "Pool") {
        return "";
    }
    // Neither `@derive` nor a hand-written `implements` can fix
    // these: the type and the contract are both builtin, so the
    // orphan rule rejects the block. Decision (ratified design decision,
    // 2026-12-23): `Id`/`Arena`/`Pool` have no `Show` at all --
    // the element is shown, never the handle or container.
    if (contract == "Show") {
        if (type.name == "Id") {
            return " Hint: '" + type.describeDiagnostic() +
                   "' is an opaque handle and does not implement "
                   "`Show` by design; do not show the handle "
                   "itself -- take the element through "
                   "`get(id)` on its `Arena`/`Pool` (or "
                   "`try_get(id)`) and show that element "
                   "instead.";
        }
        return " Hint: '" + type.describeDiagnostic() +
               "' does not implement `Show` by design; do not "
               "show the container itself -- take an element "
               "through `get(id)` (or `try_get(id)`) and show "
               "that element instead.";
    }
    return " Hint: '" + type.describeDiagnostic() +
           "' does not implement `" + contract +
           "`; construct it explicitly (`Arena[T].new()` / "
           "`Pool[T, N].new()`; an `Id` comes from `alloc`), "
           "or wrap the value in your own shape and implement `" +
           contract + "` for the wrapper.";
}

std::unique_ptr<TypeNode> cloneTypeNode(const TypeNode& type) {
    auto copy = std::make_unique<TypeNode>();
    copy->span = type.span;
    copy->name = type.name;
    copy->isIntegerConst = type.isIntegerConst;
    copy->integerConstValue = type.integerConstValue;
    copy->isTuple = type.isTuple;
    copy->isRawForeign = type.isRawForeign;
    copy->isFnType = type.isFnType;
    if (type.fnReturnType) {
        copy->fnReturnType = cloneTypeNode(*type.fnReturnType);
    }
    copy->viewKind = type.viewKind;
    copy->scopeName = type.scopeName;
    copy->viewScope = type.viewScope;
    for (const auto& param : type.params) {
        copy->params.push_back(cloneTypeNode(*param));
    }
    return copy;
}

} // namespace sema_detail

namespace {

bool isScalarShowDefaultType(const std::string& name) {
    static const std::unordered_set<std::string> scalars = {
        "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
        "Float32", "Float64", "Unit", "ArenaError", "CStrError"};
    return scalars.contains(name);
}

// binding the pattern's type parameters. A parameter matches any
// type; a concrete pattern matches only itself.
bool matchImplPattern(const ResolvedType& pattern, const ResolvedType& actual,
                      std::unordered_map<std::string, ResolvedType>& bindings) {
    if (pattern.isGeneric) {
        const auto it = bindings.find(pattern.name);
        if (it == bindings.end()) {
            bindings[pattern.name] = actual;
            return true;
        }
        return sameType(it->second, actual);
    }
    if (pattern.name != actual.name || pattern.viewKind != actual.viewKind ||
        pattern.params.size() != actual.params.size()) {
        return false;
    }
    if (!pattern.nominalIdentity.empty() && !actual.nominalIdentity.empty() &&
        pattern.nominalIdentity != actual.nominalIdentity) {
        return false;
    }
    for (size_t i = 0; i < pattern.params.size(); ++i) {
        if (!matchImplPattern(pattern.params[i], actual.params[i], bindings)) {
            return false;
        }
    }
    return true;
}

// Could two implementation patterns ever apply to the same concrete
// type? A parameter on either side matches anything, so generic
// against concrete (or generic against generic) always overlaps:
// that is exactly the specialization the design forbids.
bool implPatternsOverlap(const ResolvedType& left, const ResolvedType& right) {
    if (left.isGeneric || right.isGeneric) {
        return true;
    }
    if (left.name != right.name || left.viewKind != right.viewKind ||
        left.params.size() != right.params.size()) {
        return false;
    }
    if (!left.nominalIdentity.empty() && !right.nominalIdentity.empty() &&
        left.nominalIdentity != right.nominalIdentity) {
        return false;
    }
    for (size_t i = 0; i < left.params.size(); ++i) {
        if (!implPatternsOverlap(left.params[i], right.params[i])) {
            return false;
        }
    }
    return true;
}

// A contract is its defining-module identity, not one spelling of
// it: `Greeter` in its defining module, `Hello` through an import
// alias, and `Greeter` in a bound exported from the defining
// module are the same contract, while a same-spelled contract
// from another module is not. Name comparison remains only for
// callers that carry no identity (builtin Show/Default probes).
bool sameContract(const std::string& leftName,
                  const std::string& leftIdentity,
                  const std::string& rightName,
                  const std::string& rightIdentity) {
    if (!leftIdentity.empty() && !rightIdentity.empty()) {
        return leftIdentity == rightIdentity;
    }
    return leftName == rightName;
}

std::string describeImplTarget(const ContractImplInfo& impl) {
    std::string text = impl.targetName;
    if (!impl.targetArgs.empty()) {
        text += "[";
        for (size_t i = 0; i < impl.targetArgs.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += impl.targetArgs[i].describeDiagnostic();
        }
        text += "]";
    }
    return text;
}

} // namespace

void SemanticAnalyzer::registerBuiltinContracts() {
    // `Show` is text conversion (`value.show() -> String`, the
    // contract f-strings require) and `Default` is the explicit
    // initial value (`Type.default() -> Type`). Both are ordinary
    // stdlib contracts: user types implement or `@derive` them.
    // `Send`/`Sync` carry no methods; they are facts derived from a
    // type's contents and can only appear as bounds.
    ContractInfo show;
    show.name = "Show";
    show.identity = "builtin::Show";
    show.isBuiltin = true;
    FunctionSignature showSig;
    ResolvedType showSelf = makeOwnedType("Self");
    showSelf.isGeneric = true;
    showSig.receiverType = asViewType(showSelf, "ref");
    showSig.returnType = makeOwnedType("String");
    show.methods["show"] = showSig;
    show.methodOrder.push_back("show");
    analysisResult.contractsByName["Show"] = show;
    analysisResult.contractMethods["Show.show"] = showSig;

    ContractInfo fallback;
    fallback.name = "Default";
    fallback.identity = "builtin::Default";
    fallback.isBuiltin = true;
    FunctionSignature defaultSig;
    defaultSig.returnType = makeOwnedType("Self");
    defaultSig.returnType.isGeneric = true;
    fallback.methods["default"] = defaultSig;
    fallback.methodOrder.push_back("default");
    analysisResult.contractsByName["Default"] = fallback;
    analysisResult.contractMethods["Default.default"] = defaultSig;

    // `Hash`/`Equal` (ratified design decision, 2026-12-24) are the Set/Map key
    // contracts: `fn hash(self: ref) -> UInt64` and
    // `fn equal(self: ref, other: ref Self) -> Bool`. Equal keys
    // must hash equally; iteration order never depends on the
    // hash (insertion order), so the hash only decides lookup.
    ContractInfo hash;
    hash.name = "Hash";
    hash.identity = "builtin::Hash";
    hash.isBuiltin = true;
    FunctionSignature hashSig;
    ResolvedType hashSelf = makeOwnedType("Self");
    hashSelf.isGeneric = true;
    hashSig.receiverType = asViewType(hashSelf, "ref");
    hashSig.returnType = makePlainType("UInt64");
    hash.methods["hash"] = hashSig;
    hash.methodOrder.push_back("hash");
    analysisResult.contractsByName["Hash"] = hash;
    analysisResult.contractMethods["Hash.hash"] = hashSig;

    ContractInfo equal;
    equal.name = "Equal";
    equal.identity = "builtin::Equal";
    equal.isBuiltin = true;
    FunctionSignature equalSig;
    ResolvedType equalSelf = makeOwnedType("Self");
    equalSelf.isGeneric = true;
    equalSig.receiverType = asViewType(equalSelf, "ref");
    equalSig.paramTypes.push_back(asViewType(equalSelf, "ref"));
    equalSig.returnType = makePlainType("Bool");
    equal.methods["equal"] = equalSig;
    equal.methodOrder.push_back("equal");
    analysisResult.contractsByName["Equal"] = equal;
    analysisResult.contractMethods["Equal.equal"] = equalSig;

    // `Drop` (i68) is the compiler-called cleanup contract:
    // `fn drop(self: ref mut)` runs exactly once per owned
    // value when the value is dropped (scope exit, move
    // receiver, assign-over, container drop), before the
    // fields drop in declaration order. Only a normal shape
    // may implement it, and the method is never called
    // explicitly by user code.
    ContractInfo drop;
    drop.name = "Drop";
    drop.identity = "builtin::Drop";
    drop.isBuiltin = true;
    FunctionSignature dropSig;
    ResolvedType dropSelf = makeOwnedType("Self");
    dropSelf.isGeneric = true;
    dropSig.receiverType = asViewType(dropSelf, "ref mut");
    dropSig.returnType = makePlainType("Unit");
    drop.methods["drop"] = dropSig;
    drop.methodOrder.push_back("drop");
    analysisResult.contractsByName["Drop"] = drop;
    analysisResult.contractMethods["Drop.drop"] = dropSig;

    for (const char* name : {"Send", "Sync"}) {
        ContractInfo info;
        info.name = name;
        info.identity = std::string("builtin::") + name;
        info.isBuiltin = true;
        info.isAutoDerived = true;
        analysisResult.contractsByName[name] = info;
    }
}

std::vector<BoundInfo> SemanticAnalyzer::resolveBounds(
    const std::vector<TypeBound>& bounds,
    const std::vector<std::string>& typeParams,
    const SourceSpan& span,
    const std::string& context) {
    std::vector<BoundInfo> resolved;
    const std::unordered_set<std::string> paramSet(typeParams.begin(),
                                                   typeParams.end());
    for (const auto& bound : bounds) {
        if (!paramSet.contains(bound.param)) {
            reportError(
                bound.span.line != 0 ? bound.span : span,
                "Bound '" + bound.param + ": " + bound.contract + "' in " +
                    context + " names type parameter '" + bound.param +
                    "', which this declaration does not declare. Hint: "
                    "declare it in the brackets, for example `fn name[" +
                    bound.param + "](...) with " + bound.param + ": " +
                    bound.contract + "`, or fix the bound spelling.", "CAT0109");
            continue;
        }
        const auto contractIt = analysisResult.contractsByName.find(bound.contract);
        if (contractIt != analysisResult.contractsByName.end()) {
            // Naming a dated contract in a bound is a use of it.
            checkCompatUse(bound.span.line != 0 ? bound.span : span,
                           bound.contract, contractIt->second.compat);
        }
        if (contractIt == analysisResult.contractsByName.end()) {
            reportError(
                bound.span.line != 0 ? bound.span : span,
                "Unknown contract '" + bound.contract + "' in bound '" +
                    bound.param + ": " + bound.contract + "' of " + context +
                    ". Hint: declare `contract " + bound.contract +
                    " { ... }` in this module, import a `share contract " +
                    bound.contract + "` from its defining module, or use "
                    "a builtin contract such as `Show`, `Default`, "
                    "`Hash`, `Equal`, `Send`, `Sync`, or `Drop`.", "CAT0109");
            continue;
        }
        BoundInfo info;
        info.param = bound.param;
        info.contract = bound.contract;
        info.contractIdentity = contractIt->second.identity;
        for (const auto& arg : bound.contractArgs) {
            info.contractArgs.push_back(resolveTypeNode(arg.get(), paramSet));
        }
        if (info.contractArgs.size() != contractIt->second.typeParams.size()) {
            reportError(
                bound.span.line != 0 ? bound.span : span,
                "Contract '" + bound.contract + "' expects " +
                    std::to_string(contractIt->second.typeParams.size()) +
                    " type argument(s) in bound '" + bound.param + ": " +
                    bound.contract + "', got " +
                    std::to_string(info.contractArgs.size()) + ".", "CAT0104");
            continue;
        }
        bool duplicate = false;
        for (const auto& existing : resolved) {
            if (existing.param == info.param &&
                sameContract(existing.contract, existing.contractIdentity,
                             info.contract, info.contractIdentity) &&
                existing.contractArgs.size() == info.contractArgs.size()) {
                duplicate = true;
                for (size_t i = 0; i < existing.contractArgs.size(); ++i) {
                    duplicate = duplicate &&
                        sameType(existing.contractArgs[i], info.contractArgs[i]);
                }
            }
        }
        if (duplicate) {
            reportError(
                bound.span.line != 0 ? bound.span : span,
                "Duplicate bound '" + bound.param + ": " + bound.contract +
                    "' in " + context + ". Hint: state each bound once.", "CAT0105");
            continue;
        }
        resolved.push_back(std::move(info));
    }
    return resolved;
}

bool SemanticAnalyzer::typeImplementsContract(
    const ResolvedType& type, const std::string& contract,
    const std::vector<BoundInfo>& bounds) const {
    return satisfiesContract(type, contract, {},
                             bounds.empty() ? currentBounds : bounds);
}

std::string SemanticAnalyzer::noShowDefaultHint(
    const ResolvedType& type, const std::string& contract) const {
    std::vector<std::string> visiting;
    std::unordered_set<std::string> explored;
    int taints = 0;
    return noShowDefaultHint(type, contract, visiting, explored, taints);
}

std::string SemanticAnalyzer::noShowDefaultHint(
    const ResolvedType& type, const std::string& contract,
    std::vector<std::string>& visiting,
    std::unordered_set<std::string>& explored, int& taints) const {
    if (const std::string builtin =
            builtinNoShowDefaultHint(type, contract);
        !builtin.empty()) {
        return builtin;
    }
    if (contract != "Show") {
        return "";
    }
    // A user shape/choice whose Show is blocked inside: a
    // `@derive(Show)` field/payload, or a generic instantiation
    // (`Box[Set[Int32]]`, imported or local) whose substituted
    // member is a staged container. Name that blocker's tutor;
    // the generic fallback would suggest deriving a type that
    // already derives, or an `implements` block the orphan
    // rule rejects when the type is imported. A recursive type
    // cycles through a heap indirection, so a type already
    // being searched contributes no new blocker.
    // Growing generic recursion (`S[T] { x: Vec[S[Vec[T]]] }`)
    // mints a new instantiation key per level, so the visiting
    // stack alone never closes it; bound the search depth like
    // satisfiesContract does.
    if (visiting.size() >= 64) {
        ++taints;
        return "";
    }
    const std::string key = type.describeQualified();
    // A distinct type already searched with no blocker found
    // (and no cycle/budget taint) stays blocker-free: a
    // two-field generic nested reaches the same subterm
    // through both fields, and re-searching it per field
    // cost 2^depth.
    if (explored.contains(key)) {
        return "";
    }
    if (std::find(visiting.begin(), visiting.end(), key) !=
        visiting.end()) {
        ++taints;
        return "";
    }
    const int taintsBefore = taints;
    visiting.push_back(key);
    std::string hint;
    if (const ShapeInfo* shape = lookupShapeForType(type)) {
        const auto bindings =
            buildTypeBindings(shape->typeParams, type.params);
        for (const std::string& fieldName : shape->fieldOrder) {
            const auto fieldIt = shape->fields.find(fieldName);
            if (fieldIt == shape->fields.end()) {
                continue;
            }
            hint = noShowDefaultHint(
                substituteType(fieldIt->second, bindings), contract,
                visiting, explored, taints);
            if (!hint.empty()) {
                break;
            }
        }
    } else if (const ChoiceInfo* choice = lookupChoiceForType(type)) {
        const auto bindings =
            buildTypeBindings(choice->typeParams, type.params);
        for (const std::string& variantName : choice->variantOrder) {
            const auto variantIt = choice->variants.find(variantName);
            if (variantIt == choice->variants.end()) {
                continue;
            }
            for (const ResolvedType& payload :
                 variantIt->second.payloadTypes) {
                hint = noShowDefaultHint(
                    substituteType(payload, bindings), contract,
                    visiting, explored, taints);
                if (!hint.empty()) {
                    break;
                }
            }
            if (!hint.empty()) {
                break;
            }
        }
    }
    visiting.pop_back();
    if (hint.empty() && taints == taintsBefore) {
        explored.insert(key);
    }
    return hint;
}

bool SemanticAnalyzer::satisfiesContract(
    const ResolvedType& type,
    const std::string& contract,
    const std::vector<ResolvedType>& contractArgs,
    const std::vector<BoundInfo>& activeBounds,
    const std::string& contractIdentity,
    int depth) const {
    std::unordered_map<std::string, bool> memo;
    return satisfiesContractMemo(type, contract, contractArgs,
                                 activeBounds, contractIdentity, depth,
                                 memo);
}

bool SemanticAnalyzer::satisfiesContractMemo(
    const ResolvedType& type,
    const std::string& contract,
    const std::vector<ResolvedType>& contractArgs,
    const std::vector<BoundInfo>& activeBounds,
    const std::string& contractIdentity,
    int depth,
    std::unordered_map<std::string, bool>& memo) const {
    // Exact-depth memo: the depth cap below makes the answer
    // depth-dependent, so only a revisit at the same depth
    // (the two fields of a nested `Pair[T]`) reuses it.
    std::string key = contract + "|" + contractIdentity + "|" +
        std::to_string(depth) + "|" + type.describeQualified();
    for (const ResolvedType& arg : contractArgs) {
        key += "|" + arg.describeQualified();
    }
    if (const auto found = memo.find(key); found != memo.end()) {
        return found->second;
    }
    const bool result = satisfiesContractInner(
        type, contract, contractArgs, activeBounds, contractIdentity,
        depth, memo);
    memo[key] = result;
    return result;
}

bool SemanticAnalyzer::satisfiesContractInner(
    const ResolvedType& type,
    const std::string& contract,
    const std::vector<ResolvedType>& contractArgs,
    const std::vector<BoundInfo>& activeBounds,
    const std::string& contractIdentity,
    int depth,
    std::unordered_map<std::string, bool>& memo) const {
    if (type.isUnknown() || type.isOpaqueExternal()) {
        return true; // an earlier diagnostic already covers this type
    }
    if (depth > 64) {
        return false;
    }
    if (type.isGeneric) {
        // Inside a generic definition a parameter implements exactly
        // the contracts its bounds promise; nothing is assumed from
        // the eventual concrete type.
        for (const auto& bound : activeBounds) {
            if (bound.param != type.name ||
                !sameContract(bound.contract, bound.contractIdentity,
                              contract, contractIdentity) ||
                bound.contractArgs.size() != contractArgs.size()) {
                continue;
            }
            bool argsMatch = true;
            for (size_t i = 0; i < contractArgs.size(); ++i) {
                argsMatch = argsMatch &&
                    sameType(bound.contractArgs[i], contractArgs[i]);
            }
            if (argsMatch) {
                return true;
            }
        }
        return false;
    }
    if (contract == "Send" || contract == "Sync") {
        std::vector<std::string> visiting;
        return satisfiesSendSync(type, contract, activeBounds, visiting);
    }

    // A borrow implements what its referent implements for reading:
    // `ref T` shows exactly when `T` shows.
    if (type.isView() && type.name != "Str" && type.name != "Span") {
        ResolvedType referent = type;
        referent.viewKind.clear();
        referent.viewScope.clear();
        referent.category = TypeCategory::Owned;
        return satisfiesContractMemo(referent, contract, contractArgs,
                                 activeBounds, contractIdentity, depth + 1, memo);
    }

    if ((contract == "Hash" || contract == "Equal") &&
        isBuiltinHashEqualType(type.name) && type.params.empty()) {
        return true;
    }

    if (contract == "Show" || contract == "Default") {
        const bool show = contract == "Show";
        if (isScalarShowDefaultType(type.name) || type.name == "String" ||
            type.name == "Str") {
            return true;
        }
        const auto allParams = [&](size_t count) {
            if (type.params.size() != count) {
                return false;
            }
            for (const auto& param : type.params) {
                if (!satisfiesContractMemo(param, contract, {}, activeBounds,
                                       contractIdentity, depth + 1, memo)) {
                    return false;
                }
            }
            return true;
        };
        if (type.name == "Vec") {
            // The default collection is empty, so `Default` needs
            // nothing of the element type; showing one shows its
            // elements.
            return show ? allParams(1) : type.params.size() == 1;
        }
        if (type.name == "Set" || type.name == "Queue") {
            // `Show` is staged: no text form for these containers
            // is decided, so they do not satisfy `Show` at all
            // and every Show position (`.show()`, f-string,
            // `@derive(Show)` field, `T: Show` bound, nested in
            // a showing container) rejects in `check` with the
            // `scan`/`len()` tutor -- never at backend
            // admission. `Default` is the empty container and
            // needs nothing of the element type. (Set/Map key
            // contracts are gated where a key is constructed or
            // used, not by `default()`'s element type alone --
            // validateCollectionKeyType runs on the
            // construction call itself.)
            return !show && type.params.size() == 1;
        }
        if (type.name == "Map") {
            return !show && type.params.size() == 2;
        }
        if (type.name == "Array") {
            return type.params.size() == 2 &&
                satisfiesContractMemo(type.params.front(), contract, {},
                                  activeBounds, contractIdentity, depth + 1, memo);
        }
        if (type.name == "Maybe") {
            // `Maybe[T].default()` is `None` for every T; showing a
            // Maybe needs the payload to show.
            return show ? allParams(1) : type.params.size() == 1;
        }
        if (type.name == "Result") {
            return show && allParams(2);
        }
        if (type.name == "Tuple") {
            for (const auto& param : type.params) {
                if (!satisfiesContractMemo(param, contract, {}, activeBounds,
                                       contractIdentity, depth + 1, memo)) {
                    return false;
                }
            }
            return true;
        }
        if (type.name == "Span" || type.name == "Range") {
            return show && allParams(1);
        }
        if (type.name == "Anchor") {
            // Construction form (ratified design decision, 2026-12-23): an Anchor
            // prints as it is constructed, `Anchor.new(payload)`,
            // so it shows exactly when its payload shows. It has
            // no Default: no payload is chosen for the programmer.
            return show && allParams(1);
        }
        // Decision (ratified design decision, 2026-12-23): `Id[T]`/`Arena[T]`/
        // `Pool[T, N]` have no `Show` -- the diagnostic tutors
        // taking the element through `get` and showing that
        // element, never the handle or container itself.
        if (type.name == "Id" || type.name == "Arena" ||
            type.name == "Pool") {
            return false;
        }
    }

    // A `@derive`d contract also holds through the type's own
    // derivedContracts, which is what an importing module sees of a
    // shared shape/choice (the derive impl itself is not exported).
    // Every field/payload must satisfy the contract, exactly as
    // derive validation checked at the definition.
    if (contract == "Show" || contract == "Default" ||
        contract == "Hash" || contract == "Equal") {
        const auto derivedHolds = [&](const std::vector<std::string>& derived,
                                      const std::vector<std::string>& typeParams,
                                      const std::vector<ResolvedType>& members) {
            if (std::find(derived.begin(), derived.end(), contract) ==
                derived.end()) {
                return false;
            }
            std::unordered_map<std::string, ResolvedType> bindings;
            for (size_t i = 0; i < typeParams.size() && i < type.params.size();
                 ++i) {
                bindings[typeParams[i]] = type.params[i];
            }
            for (const auto& member : members) {
                if (!satisfiesContractMemo(substituteType(member, bindings),
                                       contract, {}, activeBounds,
                                       contractIdentity, depth + 1, memo)) {
                    return false;
                }
            }
            return true;
        };
        if (const auto* shape = lookupShapeForType(type)) {
            std::vector<ResolvedType> members;
            for (const auto& fieldName : shape->fieldOrder) {
                const auto fieldIt = shape->fields.find(fieldName);
                if (fieldIt != shape->fields.end()) {
                    members.push_back(fieldIt->second);
                }
            }
            if (derivedHolds(shape->derivedContracts, shape->typeParams,
                             members)) {
                return true;
            }
        }
        if (const auto* choice = lookupChoiceForType(type)) {
            std::vector<ResolvedType> members;
            for (const auto& variantName : choice->variantOrder) {
                const auto variantIt = choice->variants.find(variantName);
                if (variantIt != choice->variants.end()) {
                    members.insert(members.end(),
                                   variantIt->second.payloadTypes.begin(),
                                   variantIt->second.payloadTypes.end());
                }
            }
            if (derivedHolds(choice->derivedContracts, choice->typeParams,
                             members)) {
                return true;
            }
        }
    }

    // Manual and `@derive`d implementations, generic or concrete.
    for (const auto& impl : analysisResult.contractImpls) {
        if (!sameContract(impl.contractName, impl.contractIdentity,
                          contract, contractIdentity) ||
            impl.targetArgs.size() != type.params.size()) {
            continue;
        }
        // Target identity wins over spelling: an imported shape
        // alias is the same type, a same-spelled shape from
        // another module is not.
        if (!impl.targetIdentity.empty() && !type.nominalIdentity.empty()) {
            if (impl.targetIdentity != type.nominalIdentity) {
                continue;
            }
        } else if (impl.targetName != type.name) {
            continue;
        }
        std::unordered_map<std::string, ResolvedType> bindings;
        bool matched = true;
        for (size_t i = 0; i < impl.targetArgs.size(); ++i) {
            matched = matched &&
                matchImplPattern(impl.targetArgs[i], type.params[i], bindings);
        }
        if (matched && impl.contractArgs.size() == contractArgs.size()) {
            for (size_t i = 0; i < impl.contractArgs.size(); ++i) {
                matched = matched && matchImplPattern(
                    impl.contractArgs[i], contractArgs[i], bindings);
            }
        } else {
            matched = false;
        }
        if (!matched) {
            continue;
        }
        bool boundsOk = true;
        for (const auto& bound : impl.bounds) {
            const auto actualIt = bindings.find(bound.param);
            if (actualIt == bindings.end()) {
                boundsOk = false;
                break;
            }
            std::vector<ResolvedType> boundArgs;
            for (const auto& arg : bound.contractArgs) {
                boundArgs.push_back(substituteType(arg, bindings));
            }
            boundsOk = boundsOk && satisfiesContractMemo(
                actualIt->second, bound.contract, boundArgs, activeBounds,
                bound.contractIdentity, depth + 1, memo);
        }
        if (boundsOk) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::satisfiesSendSync(
    const ResolvedType& type, const std::string& contract,
    const std::vector<BoundInfo>& activeBounds,
    std::vector<std::string>& visiting) const {
    std::unordered_map<std::string, bool> memo;
    int taints = 0;
    return satisfiesSendSyncMemo(type, contract, activeBounds, visiting,
                                 memo, taints);
}

bool SemanticAnalyzer::satisfiesSendSyncMemo(
    const ResolvedType& type, const std::string& contract,
    const std::vector<BoundInfo>& activeBounds,
    std::vector<std::string>& visiting,
    std::unordered_map<std::string, bool>& memo, int& taints) const {
    const std::string key = contract + ":" + type.describeQualified();
    if (const auto found = memo.find(key); found != memo.end()) {
        return found->second;
    }
    const int taintsBefore = taints;
    const bool result = satisfiesSendSyncInner(
        type, contract, activeBounds, visiting, memo, taints);
    // A result that depended on the cycle/budget guard is
    // tainted and never memoized: the same type under a
    // different expansion stack could answer differently.
    if (taints == taintsBefore) {
        memo[key] = result;
    }
    return result;
}

bool SemanticAnalyzer::satisfiesSendSyncInner(
    const ResolvedType& type, const std::string& contract,
    const std::vector<BoundInfo>& activeBounds,
    std::vector<std::string>& visiting,
    std::unordered_map<std::string, bool>& memo, int& taints) const {
    // Send/Sync are derived from contents, never declared: a type
    // may cross to another thread (Send) or be shared between
    // threads (Sync) exactly when everything inside it may. The
    // runtime threading itself is after v1; the facts are checked
    // wherever a bound asks for them today.
    if (type.isUnknown() || type.isOpaqueExternal()) {
        return true;
    }
    if (type.isGeneric) {
        for (const auto& bound : activeBounds) {
            if (bound.param == type.name && bound.contract == contract) {
                return true;
            }
        }
        return false;
    }
    // Raw handles are the unsafe boundary; they never cross threads
    // implicitly.
    if (type.name == "RawPtr" || type.name == "RawMut" ||
        type.name == "Addr" || type.name == "Fn") {
        return false;
    }
    if (type.name == "Id") {
        // A handle is only numbers (index, generation, arena tag):
        // Send and Sync without conditions on the payload.
        return true;
    }
    if (type.isView()) {
        // A shared borrow may cross or be shared exactly when the
        // referent may be shared; an exclusive borrow may move when
        // the referent may move, and is never itself Sync.
        ResolvedType referent = type;
        referent.viewKind.clear();
        referent.viewScope.clear();
        referent.category = TypeCategory::Owned;
        if (type.viewKind == "ref mut") {
            return contract == "Send" &&
                satisfiesSendSyncMemo(referent, "Send", activeBounds, visiting, memo, taints);
        }
        return satisfiesSendSyncMemo(referent, "Sync", activeBounds, visiting, memo, taints);
    }
    if (type.name == "Span") {
        return type.params.size() == 1 &&
            satisfiesSendSyncMemo(type.params.front(), "Sync", activeBounds,
                              visiting, memo, taints);
    }
    if (isScalarShowDefaultType(type.name) || type.name == "String" ||
        type.name == "Str") {
        return true;
    }
    // Growing generic recursion (`shape S[T] { x: Vec[S[Vec[T]]] }`)
    // produces a new instantiation key at every level, so the
    // visiting stack alone never closes it; bound the expansion
    // depth like the layout computer does.
    if (visiting.size() >= 256) {
        ++taints;
        return true;
    }
    const std::string key = contract + ":" + type.describeQualified();
    if (std::find(visiting.begin(), visiting.end(), key) != visiting.end()) {
        ++taints;
        return true; // recursive type: the outer check decides
    }
    visiting.push_back(key);
    bool ok = true;
    if (type.name == "Arena" || type.name == "Pool" ||
        type.name == "Anchor" || type.name == "Vec" ||
        type.name == "Set" || type.name == "Queue" ||
        type.name == "Maybe" || type.name == "Range") {
        // Arena/Pool follow their payload (PRD section 22 point 3):
        // shared access only reads, mutation needs `ref mut`.
        ok = !type.params.empty() &&
            satisfiesSendSyncMemo(type.params.front(), contract, activeBounds,
                              visiting, memo, taints);
    } else if (type.name == "Array") {
        ok = type.params.size() == 2 &&
            satisfiesSendSyncMemo(type.params.front(), contract, activeBounds,
                              visiting, memo, taints);
    } else if (type.name == "Map" || type.name == "Result" ||
               type.name == "Tuple") {
        for (const auto& param : type.params) {
            ok = ok && satisfiesSendSyncMemo(param, contract, activeBounds,
                                         visiting, memo, taints);
        }
    } else if (const ShapeInfo* shape = lookupShapeForType(type)) {
        for (const auto& fieldName : shape->fieldOrder) {
            const auto fieldIt = shape->fields.find(fieldName);
            if (fieldIt == shape->fields.end()) {
                continue;
            }
            const ResolvedType fieldType = substituteType(
                fieldIt->second,
                buildTypeBindings(shape->typeParams, type.params));
            ok = ok && satisfiesSendSyncMemo(fieldType, contract, activeBounds,
                                         visiting, memo, taints);
        }
    } else if (const ChoiceInfo* choice = lookupChoiceForType(type)) {
        for (const auto& variantName : choice->variantOrder) {
            const auto variantIt = choice->variants.find(variantName);
            if (variantIt == choice->variants.end()) {
                continue;
            }
            for (const auto& payload : variantIt->second.payloadTypes) {
                const ResolvedType payloadType = substituteType(
                    payload,
                    buildTypeBindings(choice->typeParams, type.params));
                ok = ok && satisfiesSendSyncMemo(payloadType, contract,
                                             activeBounds, visiting, memo, taints);
            }
        }
    } else {
        ok = false;
    }
    visiting.pop_back();
    return ok;
}

void SemanticAnalyzer::checkBoundChecks(
    const std::vector<BoundCheck>& checks, const AstNode* node,
    const std::string& context) {
    for (const auto& check : checks) {
        if (satisfiesContract(check.actual, check.contract,
                              check.contractArgs, currentBounds,
                              check.contractIdentity)) {
            continue;
        }
        std::string hint;
        if (check.contract == "Default" &&
            lookupChoice(check.actual.name) != nullptr) {
            // `@derive(Default)` on a choice is rejected by
            // design (ratified design decision, 2026-12-23); tutor manual only.
            hint = " Hint: write `implements " +
                   check.actual.describeDiagnostic() +
                   " with Default { ... }` by hand in the module "
                   "that defines '" + check.actual.name +
                   "' or the contract (`@derive(Default)` on a "
                   "choice is rejected by design).";
        } else if (check.contract == "Hash" || check.contract == "Equal") {
            hint = hashEqualTutorHint(check.actual, check.contract);
        } else if (check.contract == "Show" || check.contract == "Default") {
            hint = noShowDefaultHint(check.actual, check.contract);
            if (!hint.empty()) {
                // fall through with the builtin tutor
            } else {
            hint = " Hint: add `@derive(" + check.contract + ")` to '" +
                   check.actual.name + "', or write `implements " +
                   check.actual.describeDiagnostic() + " with " + check.contract +
                   " { ... }` in the module that defines '" +
                   check.actual.name + "' or the contract.";
            }
        } else if (check.contract == "Drop") {
            hint = " Hint: only a shape can implement `Drop`, "
                   "in the module that defines it: write "
                   "`implements " + check.actual.describeDiagnostic() +
                   " with Drop { fn drop(self: ref mut) { ... } }` "
                   "there, or wrap the value in your own shape "
                   "that implements `Drop`.";
        } else if (check.contract == "Send" || check.contract == "Sync") {
            hint = " Hint: '" + check.contract +
                   "' is derived automatically from the contents of '" +
                   check.actual.describeDiagnostic() +
                   "' and cannot be implemented by hand; remove the "
                   "part that may not cross threads, or wrap it so it "
                   "stays on one thread.";
        } else {
            hint = " Hint: write `implements " + check.actual.describeDiagnostic() +
                   " with " + check.contract +
                   " { ... }` in the module that defines '" +
                   check.actual.name + "' or '" + check.contract + "'.";
        }
        reportError(
            node,
            "Type '" + check.actual.describeDiagnostic() +
                "' does not implement contract '" + check.contract +
                "' required by bound '" + check.param + ": " +
                check.contract + "' of " + context + "." + hint, "CAT0109");
    }
}

void SemanticAnalyzer::registerContractImpl(ContractImplInfo impl,
                                            const AstNode* node) {
    // Overlap: two implementations that could both apply to one
    // (type, contract) pair are rejected at the definition. There
    // is no specialization to pick between them, so exactly one
    // implementation per pair can ever exist.
    for (const auto& existing : analysisResult.contractImpls) {
        if (!impl.identity.empty() && existing.identity == impl.identity) {
            return; // the same exported implementation, seen twice
        }
        if (!sameContract(existing.contractName, existing.contractIdentity,
                          impl.contractName, impl.contractIdentity) ||
            existing.targetArgs.size() != impl.targetArgs.size() ||
            existing.contractArgs.size() != impl.contractArgs.size()) {
            continue;
        }
        if (!existing.targetIdentity.empty() &&
            !impl.targetIdentity.empty()) {
            if (existing.targetIdentity != impl.targetIdentity) {
                continue;
            }
        } else if (existing.targetName != impl.targetName) {
            continue;
        }
        bool overlaps = true;
        for (size_t i = 0; i < impl.targetArgs.size(); ++i) {
            overlaps = overlaps &&
                implPatternsOverlap(existing.targetArgs[i], impl.targetArgs[i]);
        }
        for (size_t i = 0; i < impl.contractArgs.size(); ++i) {
            overlaps = overlaps &&
                implPatternsOverlap(existing.contractArgs[i],
                                    impl.contractArgs[i]);
        }
        if (!overlaps) {
            continue;
        }
        const std::string existingKind =
            existing.isDerived ? "@derive" : "implements";
        const std::string implKind = impl.isDerived ? "@derive" : "implements";
        reportError(
            node,
            "Overlapping implementations of contract '" + impl.contractName +
                "' for type '" + describeImplTarget(impl) + "': this " +
                implKind + " can apply to the same type as the earlier " +
                existingKind + " for '" + describeImplTarget(existing) +
                "'. Cat has no specialization, so exactly one "
                "implementation per (type, contract) pair may exist. "
                "Hint: keep one of them; to cover a concrete type "
                "differently, wrap it in your own shape and implement '" +
                impl.contractName + "' for the wrapper.", "CAT0109");
        return;
    }
    analysisResult.contractImpls.push_back(std::move(impl));
}

bool SemanticAnalyzer::validateCollectionKeyType(
    const ResolvedType& keyType, const AstNode* node,
    const std::string& context) {
    if (keyType.isUnknown() || keyType.isOpaqueExternal()) {
        return true; // an earlier diagnostic already covers this type
    }
    std::vector<std::string> missing;
    for (const char* contract : {"Hash", "Equal"}) {
        if (!satisfiesContract(keyType, contract, {}, currentBounds)) {
            missing.push_back(contract);
        }
    }
    if (missing.empty()) {
        return true;
    }
    const std::string gateKey =
        (currentFunction ? currentFunction->name : std::string{}) +
        "|" + keyType.describeQualified() + "|" + context;
    if (!reportedCollectionKeyGates.insert(gateKey).second) {
        return false;
    }
    std::string named;
    for (size_t i = 0; i < missing.size(); ++i) {
        if (i != 0) {
            named += " and ";
        }
        named += "`" + missing[i] + "`";
    }
    reportError(
        node,
        "Type '" + keyType.describeDiagnostic() + "' cannot be used as " +
            context + ": it does not implement " + named +
            ", which every Set element and Map key must implement "
            "(equal keys must hash equally)." +
            hashEqualTutorHint(keyType, missing.front()),
        "CAT0109");
    return false;
}

std::optional<MethodSignature> SemanticAnalyzer::contractMethodSignature(
    const ResolvedType& receiverType, const std::string& methodName) const {
    // A method call on a generic parameter resolves through the
    // bounds of the enclosing definition: the body is checked once,
    // against exactly what the bounds promise.
    if (receiverType.isGeneric) {
        for (const auto& bound : currentBounds) {
            if (bound.param != receiverType.name) {
                continue;
            }
            const auto contractIt =
                analysisResult.contractsByName.find(bound.contract);
            if (contractIt == analysisResult.contractsByName.end()) {
                continue;
            }
            const auto methodIt = contractIt->second.methods.find(methodName);
            if (methodIt == contractIt->second.methods.end()) {
                continue;
            }
            std::unordered_map<std::string, ResolvedType> bindings;
            ResolvedType selfType = receiverType;
            selfType.viewKind.clear();
            selfType.viewScope.clear();
            if (selfType.category == TypeCategory::View) {
                selfType.category = TypeCategory::Owned;
            }
            bindings["Self"] = selfType;
            for (size_t i = 0; i < contractIt->second.typeParams.size() &&
                                i < bound.contractArgs.size();
                 ++i) {
                bindings[contractIt->second.typeParams[i]] =
                    bound.contractArgs[i];
            }
            MethodSignature signature;
            signature.name = methodName;
            signature.function = methodIt->second;
            signature.function.returnType =
                substituteType(signature.function.returnType, bindings);
            for (auto& paramType : signature.function.paramTypes) {
                paramType = substituteType(paramType, bindings);
            }
            const std::string viewKind =
                signature.function.receiverType.has_value()
                    ? signature.function.receiverType->viewKind
                    : std::string{};
            signature.receiverType = viewKind.empty()
                ? selfType
                : asViewType(selfType, viewKind);
            signature.function.receiverType = signature.receiverType;
            signature.isBuiltin = contractIt->second.isBuiltin;
            signature.contractName = bound.contract;
            signature.contractIdentity = bound.contractIdentity;
            signature.function.contractName = bound.contract;
            signature.function.contractIdentity = bound.contractIdentity;
            signature.isGenericImpl = true;
            return signature;
        }
        return std::nullopt;
    }

    // Builtin and derived `Show`/`Hash`/`Equal`: `value.show()`,
    // `value.hash()` and `value.equal(ref other)` for every type
    // that implements the contract without a hand-written method
    // (a manual method is found first by the caller).
    const std::string contractName = methodName == "show" ? "Show"
        : methodName == "hash" ? "Hash"
        : methodName == "equal" ? "Equal"
                                 : "";
    if (!contractName.empty() &&
        satisfiesContract(receiverType, contractName, {}, currentBounds)) {
        MethodSignature signature;
        signature.name = methodName;
        ResolvedType base = receiverType;
        base.viewKind.clear();
        base.viewScope.clear();
        signature.receiverType = asViewType(base, "ref");
        signature.function.receiverType = signature.receiverType;
        if (methodName == "show") {
            signature.function.returnType = makeOwnedType("String");
        } else if (methodName == "hash") {
            signature.function.returnType = makePlainType("UInt64");
        } else {
            // `other: ref Self`; a Str receiver already is the
            // borrowed view, so its other side is a plain Str.
            signature.function.paramTypes.push_back(
                base.name == "Str" ? makeStrViewType()
                                   : asViewType(base, "ref"));
            signature.function.returnType = makePlainType("Bool");
        }
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        signature.contractName = contractName;
        signature.contractIdentity = "builtin::" + contractName;
        for (const auto& impl : analysisResult.contractImpls) {
            if (impl.isDerived && impl.contractName == contractName &&
                (impl.targetName == base.name ||
                 (!impl.targetIdentity.empty() &&
                  impl.targetIdentity == base.nominalIdentity))) {
                signature.isDerived = true;
                break;
            }
        }
        return signature;
    }
    return std::nullopt;
}

} // namespace claw::frontend
