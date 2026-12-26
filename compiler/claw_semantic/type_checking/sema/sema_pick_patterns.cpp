#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <optional>
#include <utility>

namespace claw::frontend {

using namespace sema_detail;

namespace {

// One matrix row: a pattern per column. A null pattern is a wildcard
// column introduced by specializing a wildcard/binding row.
using PatternRow = std::vector<const PickPattern*>;

bool isWildcardLike(const PickPattern* pattern) {
    return !pattern || pattern->kind == PickPatternKind::Wildcard ||
        pattern->kind == PickPatternKind::Binding;
}

bool isIrrefutablePattern(const PickPattern* pattern) {
    if (isWildcardLike(pattern)) {
        return true;
    }
    if (pattern->kind == PickPatternKind::Tuple) {
        return std::all_of(
            pattern->elements.begin(), pattern->elements.end(),
            [](const std::unique_ptr<PickPattern>& element) {
                return isIrrefutablePattern(element.get());
            });
    }
    return false;
}

std::string formatPattern(const PickPattern* pattern) {
    if (isWildcardLike(pattern)) {
        return "_";
    }
    if (pattern->kind == PickPatternKind::Tuple) {
        std::string text = "(";
        for (size_t i = 0; i < pattern->elements.size(); ++i) {
            if (i > 0) {
                text += ", ";
            }
            text += formatPattern(pattern->elements[i].get());
        }
        if (pattern->elements.size() == 1) {
            text += ",";
        }
        return text + ")";
    }
    if (pattern->elements.empty()) {
        return pattern->name;
    }
    std::string text = pattern->name + "(";
    for (size_t i = 0; i < pattern->elements.size(); ++i) {
        if (i > 0) {
            text += ", ";
        }
        text += formatPattern(pattern->elements[i].get());
    }
    return text + ")";
}

bool samePatternShape(const PickPattern* left, const PickPattern* right) {
    if (isWildcardLike(left) || isWildcardLike(right)) {
        return isWildcardLike(left) && isWildcardLike(right);
    }
    if (left->kind != right->kind || left->name != right->name ||
        left->elements.size() != right->elements.size()) {
        return false;
    }
    for (size_t i = 0; i < left->elements.size(); ++i) {
        if (!samePatternShape(left->elements[i].get(), right->elements[i].get())) {
            return false;
        }
    }
    return true;
}

PatternRow restOf(const PatternRow& row) {
    return PatternRow(row.begin() + 1, row.end());
}

std::vector<PatternRow> specializeVariant(
    const std::vector<PatternRow>& rows, const std::string& tag, size_t payloadCount) {
    std::vector<PatternRow> specialized;
    for (const auto& row : rows) {
        const PickPattern* head = row.front();
        PatternRow next;
        if (isWildcardLike(head)) {
            next.assign(payloadCount, nullptr);
        } else if (head->kind == PickPatternKind::Variant && head->name == tag) {
            for (const auto& element : head->elements) {
                next.push_back(element.get());
            }
            while (next.size() < payloadCount) {
                next.push_back(nullptr);
            }
        } else {
            continue;
        }
        const PatternRow rest = restOf(row);
        next.insert(next.end(), rest.begin(), rest.end());
        specialized.push_back(std::move(next));
    }
    return specialized;
}

std::vector<PatternRow> defaultRows(const std::vector<PatternRow>& rows) {
    std::vector<PatternRow> defaults;
    for (const auto& row : rows) {
        if (isWildcardLike(row.front())) {
            defaults.push_back(restOf(row));
        }
    }
    return defaults;
}

std::vector<PatternRow> expandTupleRows(const std::vector<PatternRow>& rows, size_t arity) {
    std::vector<PatternRow> expanded;
    for (const auto& row : rows) {
        const PickPattern* head = row.front();
        PatternRow next;
        if (isWildcardLike(head)) {
            next.assign(arity, nullptr);
        } else if (head->kind == PickPatternKind::Tuple) {
            for (const auto& element : head->elements) {
                next.push_back(element.get());
            }
            while (next.size() < arity) {
                next.push_back(nullptr);
            }
        } else {
            continue;
        }
        const PatternRow rest = restOf(row);
        next.insert(next.end(), rest.begin(), rest.end());
        expanded.push_back(std::move(next));
    }
    return expanded;
}

PatternRow expandTuplePattern(const PickPattern* pattern, const PatternRow& rest, size_t arity) {
    PatternRow next;
    if (isWildcardLike(pattern)) {
        next.assign(arity, nullptr);
    } else {
        for (const auto& element : pattern->elements) {
            next.push_back(element.get());
        }
        while (next.size() < arity) {
            next.push_back(nullptr);
        }
    }
    next.insert(next.end(), rest.begin(), rest.end());
    return next;
}

std::string formatTupleWitness(const std::vector<std::string>& elements) {
    std::string text = "(";
    for (size_t i = 0; i < elements.size(); ++i) {
        if (i > 0) {
            text += ", ";
        }
        text += elements[i];
    }
    if (elements.size() == 1) {
        text += ",";
    }
    return text + ")";
}

} // namespace

namespace {

bool pickTypeContainsOwnedImpl(
    const SemanticAnalyzer& sema, const ResolvedType& type,
    std::unordered_map<std::string, int>& visiting, int depth) {
    const ChoiceInfo* choiceInfo = sema.lookupChoiceForType(type);
    const bool container = type.name == "Tuple" || choiceInfo != nullptr;
    if (type.name == "Id" || type.name == "Span" || type.isView()) {
        // Plain handles and borrowed views: Id stores no
        // payload, and Span / ref T / Str own nothing even when
        // the referent is owned, so Maybe[Id[T]], Maybe[Span[T]]
        // and the Map.get result Maybe[ref Vec[T]] own nothing
        // and may be picked straight from a try_alloc/try_span
        // call. A view of a choice/tuple owns nothing either:
        // the pattern destructures inside the referent and
        // binds its payload as a borrow (the borrowed flag in
        // validatePickPattern / registerPickPatternBindings,
        // not this predicate, carries that), and a carrier
        // holding such a view -- try_get_mut's
        // Result[ref mut Maybe[String], ArenaError] over a
        // Pool[Maybe[String], N] payload, Map.get's
        // Maybe[ref Payload] over a choice value -- binds the
        // view itself, moving and dropping nothing. Recursing
        // into a view's parameters would mistake the owner's
        // data for the carrier's and reject those picks as
        // owned temporaries.
        return false;
    }
    if (!container && type.isOwned()) {
        return true;
    }
    // Shallowest explored depth per distinct type, checked
    // before the parameter walk: a nested choice
    // (`C[C[...]]`) reaches the same subterm through both its
    // type argument and the substituted payload, and checking
    // after the parameters cost 2^depth. A revisit with no
    // more expansion budget than the first exploration
    // contributes nothing; a shallower revisit re-explores.
    const std::string key = type.describeQualified();
    const auto seen = visiting.find(key);
    if (seen != visiting.end() && seen->second <= depth) {
        return false;
    }
    visiting[key] = depth;
    for (const auto& param : type.params) {
        if (pickTypeContainsOwnedImpl(sema, param, visiting, depth)) {
            return true;
        }
    }
    // Growing generic recursion (`choice C[T] { node(Vec[C[Vec[T]]]) }`)
    // yields a new instantiation key per level; bound expansion depth.
    if (!choiceInfo || depth >= 128) {
        return false;
    }
    const auto choiceBindings =
        buildTypeBindings(choiceInfo->typeParams, type.params);
    for (const auto& [tag, variant] : choiceInfo->variants) {
        (void)tag;
        for (const auto& payloadType : variant.payloadTypes) {
            if (pickTypeContainsOwnedImpl(
                    sema, substituteType(payloadType, choiceBindings),
                    visiting, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

bool SemanticAnalyzer::pickTypeContainsOwned(const ResolvedType& type) const {
    std::unordered_map<std::string, int> visiting;
    return pickTypeContainsOwnedImpl(*this, type, visiting, 0);
}

ResolvedType SemanticAnalyzer::borrowedPickBindingType(
    const ResolvedType& payloadType) const {
    if (payloadType.isView() || payloadType.isUnknown() ||
        payloadType.isOpaqueExternal() ||
        !pickTypeContainsOwned(payloadType)) {
        return payloadType;
    }
    // Read-only even under a `ref mut` scrutinee: the binding
    // reads the owner's payload slot, and mutating or moving
    // through it is rejected by the ordinary `ref` rules with
    // their tutor hints. No new surface syntax: the pattern
    // spelling is unchanged, only the binding's type follows
    // the scrutinee's borrow, exactly as a scan item binds
    // `ref T` and Map.get hands out `Maybe[ref V]`.
    ResolvedType borrowed = payloadType;
    borrowed.viewKind = "ref";
    borrowed.viewScope.clear();
    borrowed.category = TypeCategory::View;
    return borrowed;
}

bool SemanticAnalyzer::validatePickPattern(
    PickPattern* pattern,
    const ResolvedType& type,
    const std::string& path,
    bool topLevel,
    std::vector<std::pair<PickPattern*, ResolvedType>>& bindings,
    bool borrowed) {
    if (!pattern) {
        return true;
    }
    if (pattern->kind == PickPatternKind::Wildcard) {
        return true;
    }
    if (type.isUnknown() || type.isOpaqueExternal()) {
        if (pattern->kind == PickPatternKind::Binding) {
            bindings.emplace_back(pattern, makeUnknownType());
        }
        bool valid = true;
        for (auto& element : pattern->elements) {
            valid = validatePickPattern(element.get(), makeUnknownType(), path, false, bindings, borrowed) && valid;
        }
        return valid;
    }

    if (pattern->kind == PickPatternKind::Tuple) {
        if (type.name != "Tuple") {
            reportError(
                pattern->span,
                "Tuple pick pattern at " + path + " requires a tuple value, got " + type.describeDiagnostic() +
                    ". Hint: bind the whole value with a lowercase name or '_' instead.", "CAT0108");
            return false;
        }
        if (!isPlainTupleDestructuringField(type)) {
            reportError(
                pattern->span,
                "Tuple pick patterns currently support only plain, concrete, non-view fields; got " +
                    type.describeDiagnostic() +
                    ". Hint: bind the tuple first and handle owned or view fields outside the pattern.", "CAT0108");
            return false;
        }
        if (pattern->elements.size() != type.params.size()) {
            reportError(
                pattern->span,
                "Tuple pick pattern at " + path + " expects " + std::to_string(pattern->elements.size()) +
                    (pattern->elements.size() == 1 ? " field, but the tuple has " : " fields, but the tuple has ") +
                    std::to_string(type.params.size()) + ".", "CAT0108");
            return false;
        }
        bool valid = true;
        for (size_t i = 0; i < pattern->elements.size(); ++i) {
            const bool childValid = validatePickPattern(
                pattern->elements[i].get(), type.params[i], path + "." + std::to_string(i), false, bindings,
                borrowed || type.isView());
            valid = childValid && valid;
        }
        return valid;
    }

    const ChoiceInfo* choiceInfo = lookupChoiceForType(type);

    // Name the exact spelling on a case-only miss, and the
    // owning choice when the pattern is another choice's
    // case, so a conflicting pattern teaches which side to
    // change instead of only naming the anchored type.
    const auto unknownVariantHint = [this, choiceInfo,
                                     &type](const std::string& name) {
        if (choiceInfo) {
            const auto folded = [](const std::string& text) {
                std::string lower = text;
                for (char& ch : lower) {
                    ch = static_cast<char>(
                        std::tolower(static_cast<unsigned char>(ch)));
                }
                return lower;
            };
            for (const std::string& variant : choiceInfo->variantOrder) {
                if (variant != name && folded(variant) == folded(name)) {
                    return " Did you mean '" + variant +
                           "'? Cases are case-sensitive.";
                }
            }
        }
        for (const auto& owner : bareCaseOwners(name)) {
            if (owner.first != type.name) {
                return " '" + name + "' is a case of choice '" +
                       owner.first + "', not '" + type.name + "'.";
            }
        }
        return std::string();
    };

    if (pattern->kind == PickPatternKind::Binding) {
        if (choiceInfo && choiceInfo->variants.count(pattern->name) != 0) {
            // Bare payload-free variant tag, e.g. `Ok(None)`.
            pattern->kind = PickPatternKind::Variant;
            return validatePickPattern(pattern, type, path, topLevel, bindings, borrowed);
        }
        if (pattern->name == "true" || pattern->name == "false") {
            reportError(
                pattern->span,
                "'" + pattern->name + "' is a Bool literal and cannot be used as a name. "
                "Choose a different binding name, for example 'is_" + pattern->name + "'.", "CAT0111");
            return false;
        }
        if (choiceInfo && topLevel) {
            reportError(
                pattern->span,
                "Unknown choice variant '" + pattern->name + "' for type '" + type.name +
                    "'. Hint: a name in a choice `pick` must be a variant of '" + type.name +
                    "'; use the '_' catch-all branch to handle every remaining value." +
                    unknownVariantHint(pattern->name), "CAT0108");
            return false;
        }
        if (!startsWithLowercase(pattern->name)) {
            if (choiceInfo) {
                reportError(
                    pattern->span,
                    "Unknown choice variant '" + pattern->name + "' for type '" + type.name +
                        "'. Hint: a name in a choice `pick` must be a variant of '" + type.name +
                        "'; binding names start with a lowercase letter, and '_' discards the value." +
                        unknownVariantHint(pattern->name), "CAT0108");
            } else {
                reportError(
                    pattern->span,
                    "Variable name '" + pattern->name + "' must start with a lowercase letter. "
                    "Hint: binding names are lowercase, for example `value`; a capitalized name "
                    "reads as a choice variant tag, and this position has type " +
                        type.describeDiagnostic() + ", which is not a choice.", "CAT0111");
            }
            return false;
        }
        // Lowercase name in a non-choice position binds; in a nested
        // choice position it binds the whole payload (the established
        // `Ok(inner)` form), it never silently becomes a variant.
        // Under a borrowed scrutinee an owned-containing payload
        // binds as `ref payload` (borrowedPickBindingType): reading
        // it is exact, moving or mutating through it stays rejected
        // by the ordinary `ref` rules.
        bindings.emplace_back(
            pattern,
            (borrowed || type.isView()) ? borrowedPickBindingType(type) : type);
        return true;
    }

    // Variant pattern.
    if (!choiceInfo) {
        if (type.isGeneric) {
            reportError(
                pattern->span,
                "Variant pattern '" + pattern->name + "(...)' cannot match the generic type " +
                    type.describeDiagnostic() + " yet, because its variants are not known here. Hint: bind "
                    "the whole value with a lowercase name or '_' instead.", "CAT0108");
        } else {
            reportError(
                pattern->span,
                "Pattern '" + pattern->name + "(...)' is a choice variant pattern, but this "
                "position has type " + type.describeDiagnostic() + ", which is not a choice. Hint: bind "
                "the whole value with a lowercase name or '_' instead.", "CAT0108");
        }
        return false;
    }
    const auto variantIt = choiceInfo->variants.find(pattern->name);
    if (variantIt == choiceInfo->variants.end()) {
        reportError(
            pattern->span,
            "Unknown choice variant '" + pattern->name + "' for type '" + type.name +
                "'. Hint: a name in a choice `pick` must be a variant of '" + type.name +
                "'; use the '_' catch-all branch to handle every remaining value." +
                unknownVariantHint(pattern->name), "CAT0108");
        return false;
    }
    const auto& payloadTypes = variantIt->second.payloadTypes;
    if (payloadTypes.size() != pattern->elements.size()) {
        if (topLevel) {
            reportError(
                pattern->span,
                "Branch '" + pattern->name + "' expects " + std::to_string(payloadTypes.size()) +
                    (payloadTypes.size() == 1 ? " binding, got " : " bindings, got ") +
                    std::to_string(pattern->elements.size()), "CAT0108");
        } else {
            reportError(
                pattern->span,
                "Pattern '" + pattern->name + "' expects " + std::to_string(payloadTypes.size()) +
                    (payloadTypes.size() == 1 ? " payload pattern, got " : " payload patterns, got ") +
                    std::to_string(pattern->elements.size()) + ". Hint: write one pattern per "
                    "payload value, using '_' for a payload you do not need.", "CAT0108");
        }
        return false;
    }
    const auto choiceBindings = buildTypeBindingsChecked(
        choiceInfo->typeParams, type.params, "choice '" + type.name + "'");
    bool valid = true;
    for (size_t i = 0; i < pattern->elements.size(); ++i) {
        const ResolvedType payloadType = substituteType(payloadTypes[i], choiceBindings);
        const std::string childPath = payloadTypes.size() == 1
            ? path + " payload"
            : path + " payload " + std::to_string(i);
        const bool childValid = validatePickPattern(
            pattern->elements[i].get(), payloadType, childPath, false, bindings,
            borrowed || type.isView());
        valid = childValid && valid;
    }
    return valid;
}

std::vector<ResolvedType> SemanticAnalyzer::analyzePickBranches(
    std::vector<PickBranch>& branches,
    Expr* scrutinee,
    const SourceSpan& ownerSpan,
    const ResolvedType& pickedType,
    const ResolvedType* expectedType,
    bool valueRequired) {
    const ChoiceInfo* choiceInfo = (pickedType.isUnknown() || pickedType.isOpaqueExternal())
        ? nullptr
        : lookupChoiceForType(pickedType);
    const bool tupleValue = pickedType.name == "Tuple";
    const bool matrixKnown = !pickedType.isUnknown() && !pickedType.isOpaqueExternal();

    if (valueRequired && matrixKnown && !choiceInfo && !tupleValue) {
        const bool irrefutableBranch = std::any_of(
            branches.begin(), branches.end(), [](const PickBranch& branch) {
                return branch.pattern && isWildcardLike(branch.pattern.get()) &&
                    (branch.pattern->kind == PickPatternKind::Wildcard ||
                     startsWithLowercase(branch.pattern->name));
            });
        if (!irrefutableBranch) {
            reportError(
                ownerSpan,
                "A pick expression over " + pickedType.describeDiagnostic() +
                    " needs an irrefutable branch to prove exhaustiveness. Hint: add a binding "
                    "branch like `value { ... }` or the '_' catch-all.", "CAT0108");
        }
    }

    // Pattern-matrix helpers (PRD section 4: exhaustiveness by matrix
    // specialization). Payload types are substituted per column type.
    std::unordered_map<std::string, std::vector<ResolvedType>> payloadCache;
    const auto payloadTypesOf = [this, &payloadCache](const ResolvedType& type, const std::string& tag) {
        const std::string cacheKey = type.describeQualified() + "::" + tag;
        if (const auto cached = payloadCache.find(cacheKey); cached != payloadCache.end()) {
            return cached->second;
        }
        std::vector<ResolvedType> payloads;
        const ChoiceInfo* info = lookupChoiceForType(type);
        if (!info) {
            return payloads;
        }
        const auto variantIt = info->variants.find(tag);
        if (variantIt == info->variants.end()) {
            return payloads;
        }
        const auto choiceBindings = buildTypeBindingsChecked(
            info->typeParams, type.params, "choice '" + type.name + "'");
        for (const auto& payloadType : variantIt->second.payloadTypes) {
            payloads.push_back(substituteType(payloadType, choiceBindings));
        }
        payloadCache.emplace(cacheKey, payloads);
        return payloads;
    };

    std::function<bool(const std::vector<PatternRow>&, const PatternRow&, const std::vector<ResolvedType>&)>
        useful = [&](const std::vector<PatternRow>& rows, const PatternRow& query,
                     const std::vector<ResolvedType>& types) -> bool {
        if (types.empty()) {
            return rows.empty();
        }
        const ResolvedType& type = types.front();
        const std::vector<ResolvedType> restTypes(types.begin() + 1, types.end());
        const PickPattern* head = query.front();
        if (type.name == "Tuple") {
            std::vector<ResolvedType> expandedTypes = type.params;
            expandedTypes.insert(expandedTypes.end(), restTypes.begin(), restTypes.end());
            return useful(
                expandTupleRows(rows, type.params.size()),
                expandTuplePattern(head, restOf(query), type.params.size()),
                expandedTypes);
        }
        const ChoiceInfo* info = lookupChoiceForType(type);
        if (info && head && head->kind == PickPatternKind::Variant) {
            const std::vector<ResolvedType> payloads = payloadTypesOf(type, head->name);
            std::vector<ResolvedType> expandedTypes = payloads;
            expandedTypes.insert(expandedTypes.end(), restTypes.begin(), restTypes.end());
            PatternRow next;
            for (const auto& element : head->elements) {
                next.push_back(element.get());
            }
            while (next.size() < payloads.size()) {
                next.push_back(nullptr);
            }
            const PatternRow rest = restOf(query);
            next.insert(next.end(), rest.begin(), rest.end());
            return useful(specializeVariant(rows, head->name, payloads.size()), next, expandedTypes);
        }
        if (info) {
            std::unordered_set<std::string> present;
            for (const auto& row : rows) {
                if (row.front() && row.front()->kind == PickPatternKind::Variant) {
                    present.insert(row.front()->name);
                }
            }
            if (present.size() == info->variantOrder.size()) {
                for (const auto& tag : info->variantOrder) {
                    const std::vector<ResolvedType> payloads = payloadTypesOf(type, tag);
                    std::vector<ResolvedType> expandedTypes = payloads;
                    expandedTypes.insert(expandedTypes.end(), restTypes.begin(), restTypes.end());
                    PatternRow next(payloads.size(), nullptr);
                    const PatternRow rest = restOf(query);
                    next.insert(next.end(), rest.begin(), rest.end());
                    if (useful(specializeVariant(rows, tag, payloads.size()), next, expandedTypes)) {
                        return true;
                    }
                }
                return false;
            }
        }
        return useful(defaultRows(rows), restOf(query), restTypes);
    };

    std::function<std::optional<std::vector<std::string>>(
        const std::vector<PatternRow>&, const std::vector<ResolvedType>&)>
        witness = [&](const std::vector<PatternRow>& rows,
                      const std::vector<ResolvedType>& types) -> std::optional<std::vector<std::string>> {
        if (types.empty()) {
            if (rows.empty()) {
                return std::vector<std::string>{};
            }
            return std::nullopt;
        }
        if (rows.empty()) {
            return std::vector<std::string>(types.size(), "_");
        }
        const ResolvedType& type = types.front();
        const std::vector<ResolvedType> restTypes(types.begin() + 1, types.end());
        if (type.name == "Tuple") {
            std::vector<ResolvedType> expandedTypes = type.params;
            expandedTypes.insert(expandedTypes.end(), restTypes.begin(), restTypes.end());
            const auto found = witness(expandTupleRows(rows, type.params.size()), expandedTypes);
            if (!found) {
                return std::nullopt;
            }
            std::vector<std::string> result;
            result.push_back(formatTupleWitness(
                std::vector<std::string>(found->begin(), found->begin() + type.params.size())));
            result.insert(result.end(), found->begin() + type.params.size(), found->end());
            return result;
        }
        const ChoiceInfo* info = lookupChoiceForType(type);
        if (info) {
            std::unordered_set<std::string> present;
            for (const auto& row : rows) {
                if (row.front() && row.front()->kind == PickPatternKind::Variant) {
                    present.insert(row.front()->name);
                }
            }
            if (present.size() == info->variantOrder.size()) {
                for (const auto& tag : info->variantOrder) {
                    const std::vector<ResolvedType> payloads = payloadTypesOf(type, tag);
                    std::vector<ResolvedType> expandedTypes = payloads;
                    expandedTypes.insert(expandedTypes.end(), restTypes.begin(), restTypes.end());
                    const auto found = witness(specializeVariant(rows, tag, payloads.size()), expandedTypes);
                    if (found) {
                        std::string head = tag;
                        if (!payloads.empty()) {
                            head += "(";
                            for (size_t i = 0; i < payloads.size(); ++i) {
                                if (i > 0) {
                                    head += ", ";
                                }
                                head += (*found)[i];
                            }
                            head += ")";
                        }
                        std::vector<std::string> result{head};
                        result.insert(result.end(), found->begin() + payloads.size(), found->end());
                        return result;
                    }
                }
                return std::nullopt;
            }
            const auto found = witness(defaultRows(rows), restTypes);
            if (!found) {
                return std::nullopt;
            }
            std::string missing;
            for (const auto& tag : info->variantOrder) {
                if (present.count(tag) == 0) {
                    missing = tag;
                    break;
                }
            }
            const std::vector<ResolvedType> payloads = payloadTypesOf(type, missing);
            std::string head = missing;
            if (!payloads.empty()) {
                head += "(";
                for (size_t i = 0; i < payloads.size(); ++i) {
                    if (i > 0) {
                        head += ", ";
                    }
                    head += "_";
                }
                head += ")";
            }
            std::vector<std::string> result{head};
            result.insert(result.end(), found->begin(), found->end());
            return result;
        }
        const auto found = witness(defaultRows(rows), restTypes);
        if (!found) {
            return std::nullopt;
        }
        std::vector<std::string> result{"_"};
        result.insert(result.end(), found->begin(), found->end());
        return result;
    };

    std::vector<ResolvedType> branchTypes;
    const FnCategoryState entryCategories = snapshotFnCategories();
    std::vector<FnCategoryState> branchEnds;
    std::vector<PatternRow> previousRows;
    bool wildcardSeen = false;
    bool bindingSeen = false;
    bool tupleIrrefutableSeen = false;
    bool allPatternsValid = matrixKnown;

    for (size_t branchIndex = 0; branchIndex < branches.size(); ++branchIndex) {
        auto& branch = branches[branchIndex];
        const bool bindingBranch = preparePickBindingBranch(branch, scrutinee, pickedType);
        const bool isWildcard = branch.pattern &&
            (branch.pattern->kind == PickPatternKind::Wildcard || bindingBranch);

        std::vector<std::pair<PickPattern*, ResolvedType>> bindings;
        bool patternValid = true;
        if (bindingBranch && branch.tag == "_") {
            // The rewrite inserted `val name = scrutinee` into the body;
            // that binding is defined when the body is analyzed.
        } else if (bindingBranch && branch.pattern) {
            // Rejected binding/variant branch: still define its names
            // (unknown type) so the body does not cascade errors.
            patternValid = false;
            validatePickPattern(
                branch.pattern.get(), makeUnknownType(), "value", true, bindings);
        } else if (branch.pattern) {
            patternValid = validatePickPattern(
                branch.pattern.get(), pickedType, "value", true, bindings,
                pickedType.isView());
        }
        allPatternsValid = allPatternsValid && patternValid;
        if (!patternValid && branch.pattern) {
            // Define any binding the failed validation did not reach,
            // so the branch body does not cascade undefined names.
            std::function<void(PickPattern*)> collectUnknown = [&](PickPattern* node) {
                if (!node) {
                    return;
                }
                if (node->kind == PickPatternKind::Binding &&
                    std::none_of(bindings.begin(), bindings.end(),
                                 [&](const auto& entry) { return entry.first == node; })) {
                    bindings.emplace_back(node, makeUnknownType());
                }
                for (auto& element : node->elements) {
                    collectUnknown(element.get());
                }
            };
            collectUnknown(branch.pattern.get());
        }

        if (wildcardSeen) {
            if (isWildcard && !bindingBranch) {
                if (bindingSeen) {
                    reportError(
                        branch.span,
                        "Unreachable pick branch after an irrefutable binding or '_' catch-all branch.", "CAT0108");
                } else {
                    reportError(branch.span, "Duplicate pick branch: _", "CAT0108");
                }
            } else if (bindingBranch) {
                reportError(
                    branch.span,
                    "Unreachable pick branch after an irrefutable binding or '_' catch-all branch.", "CAT0108");
            } else {
                reportError(branch.span, "Unreachable pick branch after the '_' catch-all branch.", "CAT0108");
            }
        } else if (isWildcard && !bindingBranch) {
            if (tupleIrrefutableSeen) {
                reportError(branch.span, "Unreachable pick branch after an irrefutable tuple pattern.", "CAT0108");
            }
            if (branchIndex + 1 != branches.size()) {
                reportError(branch.span, "The '_' catch-all branch must be the last branch in a pick.", "CAT0108");
            }
        } else if (!bindingBranch && tupleIrrefutableSeen && branch.pattern &&
                   branch.pattern->kind == PickPatternKind::Tuple) {
            reportError(branch.span, "Unreachable pick branch after an irrefutable tuple pattern.", "CAT0108");
        } else if (!bindingBranch && patternValid && matrixKnown && !previousRows.empty() &&
                   !useful(previousRows, PatternRow{branch.pattern.get()},
                           std::vector<ResolvedType>{pickedType})) {
            const bool duplicate = std::any_of(
                previousRows.begin(), previousRows.end(), [&](const PatternRow& row) {
                    return samePatternShape(row.front(), branch.pattern.get());
                });
            if (duplicate) {
                reportError(branch.span, "Duplicate pick branch: " + formatPattern(branch.pattern.get()), "CAT0108");
            } else {
                reportError(
                    branch.span,
                    "Unreachable pick branch: `" + formatPattern(branch.pattern.get()) +
                        "` is already covered by the earlier branches. Hint: remove this branch, "
                        "or move it before the branch that covers it.", "CAT0108");
            }
        }

        if (isWildcard) {
            wildcardSeen = true;
            bindingSeen = bindingSeen || bindingBranch;
        }
        if (branch.pattern && branch.pattern->kind == PickPatternKind::Tuple &&
            isIrrefutablePattern(branch.pattern.get())) {
            tupleIrrefutableSeen = true;
        }
        // An invalid pattern (unknown variant, wrong payload
        // count) already carries its CAT0108; keeping it out
        // of the matrix stops it reading as a wildcard row
        // that makes every later branch unreachable.
        if (branch.pattern && patternValid) {
            previousRows.push_back(PatternRow{branch.pattern.get()});
        }

        // Each branch starts from the entry slot categories:
        // one branch rebinding a slot to a borrow literal must
        // not poison the next branch's reading of it, and the
        // merge below joins exactly the branch ends.
        restoreFnCategories(entryCategories);
        enterSemanticScope();
        branch.bindings.clear();
        branch.bindingKeys.clear();
        for (auto& [node, bindingType] : bindings) {
            branch.bindings.push_back(node->name);
            branch.bindingKeys.emplace_back();
            // A borrow-carrying payload borrows exactly
            // what the scrutinee carrier borrows, so
            // returning or re-wrapping it forwards the
            // scrutinee's whole may-set.
            defineVariable(
                node->name,
                patternValid ? bindingType : makeUnknownType(),
                false,
                "Duplicate pick binding: " + node->name,
                node->span,
                patternValid && typeMayCarryFnProvenance(bindingType)
                    ? resolveViewSources(scrutinee)
                    : std::nullopt,
                nullptr,
                &node->backendBindingKey,
                BindingOrigin::Pattern);
            branch.bindingKeys.back() = node->backendBindingKey;
        }
        ++conditionalDepth;
        if (valueRequired) {
            branchTypes.push_back(analyzeBlockValue(branch.body.get(), expectedType));
            if (branchTypes.back().name != "Never") {
                branchEnds.push_back(snapshotFnCategories());
            }
        } else {
            analyzeBlock(branch.body.get());
            if (!blockDefinitelyTerminates(branch.body.get())) {
                branchEnds.push_back(snapshotFnCategories());
            }
        }
        --conditionalDepth;
        exitSemanticScope();
    }

    bool exhaustive = wildcardSeen || tupleIrrefutableSeen;
    if (allPatternsValid && !wildcardSeen && (choiceInfo || tupleValue)) {
        const auto missing = witness(previousRows, std::vector<ResolvedType>{pickedType});
        exhaustive = exhaustive || !missing.has_value();
        if (missing && !missing->empty()) {
            const std::string missingCase = missing->front();
            if (choiceInfo) {
                reportError(
                    ownerSpan,
                    "Non-exhaustive pick for choice type '" + pickedType.name +
                        "'. Missing case: `" + missingCase + "`. Hint: add a branch for `" +
                        missingCase + "`, or a '_' catch-all branch for every remaining value.", "CAT0108");
            } else {
                reportError(
                    ownerSpan,
                    "Non-exhaustive pick for tuple type '" + pickedType.describeDiagnostic() +
                        "'. Missing case: `" + missingCase + "`. Hint: add a branch for `" +
                        missingCase + "`, or a '_' catch-all branch for every remaining value.", "CAT0108");
            }
        }
    }

    // A non-exhaustive pick may fall through with the entry
    // categories; an exhaustive one merges exactly its branch
    // ends (terminating branches excluded above).
    joinFnCategories(entryCategories, branchEnds, !exhaustive);
    return branchTypes;
}

} // namespace claw::frontend
