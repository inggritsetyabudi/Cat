#include "claw_ownership/ownership_claim_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_semantic/type_checking/sema.h"

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace claw::frontend {

using namespace ownership_detail;

namespace {

using PlacePath = std::vector<std::string>;
using PlaceSet = std::set<PlacePath>;

bool isIndexSegment(const std::string& segment) {
    return segment.size() >= 2 && segment.front() == '[' &&
        segment.back() == ']';
}

// Segment match for proof lookup: a proven every-element
// place (`[]`) proves a literal-index scan, never the
// reverse.
bool proofSegmentMatches(const std::string& proof,
                         const std::string& place) {
    return proof == place ||
        (proof == "[]" && isIndexSegment(place));
}

// Segment overlap for invalidation: mutating one element
// may mutate the every-element place and vice versa.
bool segmentOverlaps(const std::string& left,
                     const std::string& right) {
    return left == right ||
        (isIndexSegment(left) && isIndexSegment(right) &&
         (left == "[]" || right == "[]"));
}

bool pathOverlaps(const PlacePath& left,
                  const PlacePath& right) {
    const size_t shared =
        std::min(left.size(), right.size());
    for (size_t i = 0; i < shared; ++i) {
        if (!segmentOverlaps(left[i], right[i])) {
            return false;
        }
    }
    return true;
}

bool pathAtOrUnder(const PlacePath& path,
                   const PlacePath& prefix) {
    if (path.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (!segmentOverlaps(path[i], prefix[i])) {
            return false;
        }
    }
    return true;
}

PlaceSet shiftedPlaces(const PlaceSet& places,
                       const PlacePath& prefix) {
    PlaceSet result;
    for (const PlacePath& place : places) {
        if (!pathAtOrUnder(place, prefix)) {
            continue;
        }
        // The shifted place is proven only when every
        // segment of the prefix was matched by the proof
        // itself (an every-element proof under a literal
        // index is exact; a literal-element proof under
        // an unknown index is not).
        bool exact = true;
        for (size_t i = 0; i < prefix.size(); ++i) {
            if (!proofSegmentMatches(place[i],
                                     prefix[i])) {
                exact = false;
            }
        }
        if (!exact) {
            continue;
        }
        result.insert(PlacePath(
            place.begin() +
                static_cast<std::ptrdiff_t>(prefix.size()),
            place.end()));
    }
    return result;
}

PlaceSet prefixedPlaces(const PlaceSet& places,
                        const PlacePath& prefix) {
    PlaceSet result;
    for (const PlacePath& place : places) {
        PlacePath prefixed = prefix;
        prefixed.insert(prefixed.end(), place.begin(),
                        place.end());
        result.insert(std::move(prefixed));
    }
    return result;
}

void syncAtMostOneBool(TrackedVar& state) {
    state.provenAtMostOneElement =
        state.provenAtMostOnePlaces.has_value() &&
        state.provenAtMostOnePlaces->count(PlacePath{}) != 0;
}

PlaceSet placesOfState(const TrackedVar& state) {
    if (state.provenAtMostOnePlaces.has_value()) {
        return *state.provenAtMostOnePlaces;
    }
    PlaceSet places;
    if (state.provenAtMostOneElement) {
        places.insert(PlacePath{});
    }
    return places;
}

struct PlaceRef {
    std::string rootName;
    PlacePath path;
};

// The place an expression names: a binding, a field or
// element of one, or a borrow of one. Anything else
// (a call result, a literal) names no tracked place.
std::optional<PlaceRef> resolvePlaceRef(const Expr* expr) {
    PlacePath reversed;
    const Expr* node = expr;
    while (node) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(node)) {
            reversed.push_back(member->member);
            node = member->object.get();
        } else if (const auto* index =
                       dynamic_cast<const IndexExpr*>(
                           node)) {
            if (const auto* literal =
                    dynamic_cast<const IntExpr*>(
                        index->index.get())) {
                reversed.push_back("[" + literal->value +
                                   "]");
            } else {
                reversed.push_back("[]");
            }
            node = index->object.get();
        } else if (const auto* borrow =
                       dynamic_cast<const BorrowExpr*>(
                           node)) {
            node = borrow->target.get();
        } else {
            break;
        }
    }
    const auto* ident =
        dynamic_cast<const IdentExpr*>(node);
    if (!ident) {
        return std::nullopt;
    }
    PlaceRef place;
    place.rootName = ident->name;
    place.path.assign(reversed.rbegin(), reversed.rend());
    return place;
}

bool isSlotContainerType(const std::string& name) {
    return name == "Arena" || name == "Pool" ||
        name == "Map" || name == "Set" || name == "Queue";
}

} // namespace

std::set<std::vector<std::string>>
OwnershipChecker::provenAtMostOnePlacesOf(
    const Expr* expr) const {
    PlaceSet places;
    if (!expr) {
        return places;
    }
    const ResolvedType type =
        stripClaimView(typeOfExpr(expr));
    if (type.name == "Array" && type.params.size() == 2 &&
        (type.params[1].name == "0" ||
         type.params[1].name == "1")) {
        places.insert(PlacePath{});
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        if (array->elements.size() <=
            (array->isMap ? size_t{2} : size_t{1})) {
            places.insert(PlacePath{});
        }
        if (!array->isMap && !array->elements.empty()) {
            // An element place is proven only when
            // every element proves it: `vec[vec[1],
            // vec[1, 2]]` proves nothing about the
            // second element's length.
            PlaceSet common = provenAtMostOnePlacesOf(
                array->elements.front().get());
            for (size_t i = 1;
                 i < array->elements.size(); ++i) {
                const PlaceSet inner =
                    provenAtMostOnePlacesOf(
                        array->elements[i].get());
                for (auto it = common.begin();
                     it != common.end();) {
                    if (!inner.count(*it)) {
                        it = common.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            const PlaceSet prefixed =
                prefixedPlaces(common, PlacePath{"[]"});
            places.insert(prefixed.begin(),
                          prefixed.end());
        }
        return places;
    }
    if (const auto* text =
            dynamic_cast<const StringExpr*>(expr)) {
        if (text->value.size() <= 1) {
            places.insert(PlacePath{});
        }
        return places;
    }
    if (const auto* range =
            dynamic_cast<const BinaryExpr*>(expr);
        range && (range->op == ".." || range->op == "..=")) {
        const auto bound = [](const Expr* side)
            -> std::optional<long long> {
            bool negative = false;
            if (const auto* unary =
                    dynamic_cast<const UnaryExpr*>(side);
                unary && unary->op == "-") {
                negative = true;
                side = unary->operand.get();
            }
            const auto* literal =
                dynamic_cast<const IntExpr*>(side);
            if (!literal || literal->value.empty() ||
                literal->value.size() > 6) {
                return std::nullopt;
            }
            long long value = 0;
            for (const char digit : literal->value) {
                if (digit < '0' || digit > '9') {
                    return std::nullopt;
                }
                value = value * 10 + (digit - '0');
            }
            return negative ? -value : value;
        };
        const auto start = bound(range->left.get());
        const auto end = bound(range->right.get());
        if (start.has_value() && end.has_value() &&
            *end - *start +
                    (range->op == "..=" ? 1 : 0) <=
                1) {
            places.insert(PlacePath{});
        }
        return places;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        const auto found = varStates.find(ident->name);
        if (found != varStates.end()) {
            const PlaceSet bound =
                placesOfState(found->second);
            places.insert(bound.begin(), bound.end());
        }
        return places;
    }
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(expr)) {
        return provenAtMostOnePlacesOf(
            borrow->target.get());
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        const PlaceSet object =
            provenAtMostOnePlacesOf(member->object.get());
        return shiftedPlaces(object,
                             PlacePath{member->member});
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        std::string segment = "[]";
        if (const auto* literal =
                dynamic_cast<const IntExpr*>(
                    index->index.get())) {
            segment = "[" + literal->value + "]";
        }
        const PlaceSet object =
            provenAtMostOnePlacesOf(index->object.get());
        return shiftedPlaces(object, PlacePath{segment});
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field : shape->fields) {
            const PlaceSet inner =
                provenAtMostOnePlacesOf(field.value.get());
            const PlaceSet prefixed =
                prefixedPlaces(inner, PlacePath{field.name});
            places.insert(prefixed.begin(),
                          prefixed.end());
        }
        return places;
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (size_t i = 0; i < tuple->elements.size();
             ++i) {
            const PlaceSet inner = provenAtMostOnePlacesOf(
                tuple->elements[i].get());
            const PlaceSet prefixed = prefixedPlaces(
                inner, PlacePath{std::to_string(i)});
            places.insert(prefixed.begin(),
                          prefixed.end());
        }
        return places;
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get());
            member &&
            ((member->member == "span" &&
              call->args.empty()) ||
             member->member == "clone" ||
             member->member == "as_str" ||
             member->member == "to_string")) {
            // A whole-collection span/clone/text view
            // holds no more elements than its source; a
            // bounded span proves nothing here.
            return provenAtMostOnePlacesOf(
                member->object.get());
        }
        // A one-payload wrapper carries its payload's
        // places under the payload step.
        const bool wrapper =
            (dynamic_cast<const IdentExpr*>(
                 call->callee.get()) &&
             call->args.size() == 1 &&
             (type.name == "Maybe" ||
              type.name == "Result")) ||
            (dynamic_cast<const MemberExpr*>(
                 call->callee.get()) &&
             call->args.size() == 1 &&
             type.name == "Anchor");
        if (wrapper) {
            return prefixedPlaces(
                provenAtMostOnePlacesOf(
                    call->args.front().get()),
                PlacePath{"[]"});
        }
        return places;
    }
    const auto branchTailPlaces =
        [&](const BlockStmt* block) -> PlaceSet {
        if (!block || block->statements.empty()) {
            return PlaceSet{};
        }
        const auto* tail = dynamic_cast<const ExprStmt*>(
            block->statements.back().get());
        if (!tail || !tail->expr) {
            return PlaceSet{};
        }
        return provenAtMostOnePlacesOf(tail->expr.get());
    };
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        PlaceSet result =
            branchTailPlaces(ifExpr->thenBlock.get());
        const PlaceSet other =
            branchTailPlaces(ifExpr->elseBlock.get());
        for (auto it = result.begin();
             it != result.end();) {
            if (!other.count(*it)) {
                it = result.erase(it);
            } else {
                ++it;
            }
        }
        return result;
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (pick->branches.empty()) {
            return places;
        }
        PlaceSet result =
            branchTailPlaces(pick->branches.front()
                                 .body.get());
        for (size_t i = 1; i < pick->branches.size();
             ++i) {
            const PlaceSet other = branchTailPlaces(
                pick->branches[i].body.get());
            for (auto it = result.begin();
                 it != result.end();) {
                if (!other.count(*it)) {
                    it = result.erase(it);
                } else {
                    ++it;
                }
            }
        }
        return result;
    }
    return places;
}

bool OwnershipChecker::provenAtMostOneElement(
    const Expr* expr) const {
    return provenAtMostOnePlacesOf(expr).count(
               PlacePath{}) != 0;
}

namespace {

// The ultimate owned places a tracked place may name:
// the binding itself when it owns its value, otherwise
// every owner its lexical/active borrow tokens name
// (a `ref mut` alias, a Span, a slot carrier whose
// derivation does not spell the element step, a branch
// alias naming two owners), composed with the place
// path inside the alias.
std::vector<PlaceRef> ultimatePlaces(
    const std::unordered_map<std::string, TrackedVar>&
        varStates,
    const PlaceRef& place) {
    std::vector<PlaceRef> result;
    std::set<std::pair<std::string, PlacePath>> visited;
    std::vector<PlaceRef> worklist{place};
    while (!worklist.empty()) {
        PlaceRef current = worklist.back();
        worklist.pop_back();
        if (!visited.insert(
                        {current.rootName, current.path})
                 .second) {
            continue;
        }
        const auto found = varStates.find(current.rootName);
        if (found == varStates.end()) {
            continue;
        }
        const TrackedVar& state = found->second;
        if (!state.type->isView() &&
            !isBorrowCarrierType(state.type)) {
            result.push_back(current);
            continue;
        }
        std::vector<BorrowToken> tokens;
        if (state.lexicalBorrow.has_value()) {
            tokens.push_back(*state.lexicalBorrow);
        }
        if (!state.backendBindingKey.empty()) {
            for (const auto& [name, owner] : varStates) {
                (void)name;
                for (const BorrowToken& active :
                     owner.activeBorrows) {
                    if (active.carrierBindingKey ==
                            state.backendBindingKey &&
                        active.viewKind == "ref mut") {
                        tokens.push_back(active);
                    }
                }
            }
        }
        bool resolved = false;
        for (const BorrowToken& token : tokens) {
            std::string ownerName;
            const TrackedVar* ownerState = nullptr;
            for (const auto& [name, owner] : varStates) {
                if (owner.bindingIdentity ==
                    token.rootBindingIdentity) {
                    ownerName = name;
                    ownerState = &owner;
                    break;
                }
            }
            if (!ownerState) {
                continue;
            }
            resolved = true;
            PlacePath path = token.accessPath;
            // A slot carrier derivation (`get_mut`
            // payload) names the container without the
            // element step; the place it writes is the
            // element place, exactly as the sibling
            // proof composes it.
            if (isSlotContainerType(
                    ownerState->type->name) &&
                (path.empty() || path.back() != "[]") &&
                !ownerState->type->isView() &&
                !isBorrowCarrierType(ownerState->type)) {
                path.push_back("[]");
            }
            path.insert(path.end(), current.path.begin(),
                        current.path.end());
            worklist.push_back(
                PlaceRef{ownerName, std::move(path)});
        }
        if (!resolved) {
            // The alias's own proof still ends with a
            // mutation through it even when its owner is
            // a parameter or otherwise untracked here.
            result.push_back(current);
        }
    }
    return result;
}

enum class ProofUpdate { ClearExact, ClearAtOrUnder, SetExact };

void applyProofUpdate(
    std::unordered_map<std::string, TrackedVar>& varStates,
    const PlaceRef& place, ProofUpdate update) {
    const std::vector<PlaceRef> ultimates =
        ultimatePlaces(varStates, place);
    std::set<std::string> touched;
    const auto applyTo = [&](const std::string& name,
                             const PlacePath& path) {
        const auto found = varStates.find(name);
        if (found == varStates.end()) {
            return;
        }
        TrackedVar& state = found->second;
        PlaceSet places = placesOfState(state);
        if (update == ProofUpdate::SetExact) {
            places.insert(path);
        } else {
            for (auto it = places.begin();
                 it != places.end();) {
                const bool hit =
                    update == ProofUpdate::ClearExact
                        ? (it->size() == path.size() &&
                           pathOverlaps(*it, path))
                        : pathAtOrUnder(*it, path);
                if (hit) {
                    it = places.erase(it);
                } else {
                    ++it;
                }
            }
        }
        state.provenAtMostOnePlaces = std::move(places);
        syncAtMostOneBool(state);
        // Exact counts (integrasi62 residual): an
        // uncounted length change at a place ends the
        // count proof at and under it (a counted store
        // or extraction re-records the place's own
        // count after this update); a clear/reset
        // proves the place empty and ends every count
        // under it. Counts at disjoint places (a
        // sibling field container) survive.
        if (!state.provenExactElementCounts.empty()) {
            auto& counts =
                state.provenExactElementCounts.mut();
            for (auto it = counts.begin();
                 it != counts.end();) {
                const bool hit =
                    update == ProofUpdate::SetExact
                        ? (it->first.size() >
                               path.size() &&
                           pathAtOrUnder(it->first,
                                         path))
                        : pathAtOrUnder(it->first, path);
                if (hit) {
                    it = counts.erase(it);
                } else {
                    ++it;
                }
            }
            if (update == ProofUpdate::SetExact) {
                counts[path] = 0;
            }
        } else if (update == ProofUpdate::SetExact) {
            state.provenExactElementCounts.mut()[path] =
                0;
        }
        touched.insert(name);
    };
    // The spelled root binding itself (an alias whose
    // proof rides on it) and every ultimate owner.
    applyTo(place.rootName, place.path);
    for (const PlaceRef& ultimate : ultimates) {
        applyTo(ultimate.rootName, ultimate.path);
    }
    // Alias bindings of an ultimate owner at the mutated
    // place: their own proof names the same collection.
    for (const PlaceRef& ultimate : ultimates) {
        const auto ownerFound =
            varStates.find(ultimate.rootName);
        if (ownerFound == varStates.end()) {
            continue;
        }
        const std::string ownerIdentity =
            ownerFound->second.bindingIdentity;
        std::vector<std::string> aliasNames;
        for (const auto& [name, state] : varStates) {
            if (touched.count(name) ||
                !state.lexicalBorrow.has_value() ||
                state.lexicalBorrow->rootBindingIdentity !=
                    ownerIdentity) {
                continue;
            }
            const PlacePath& aliasPath =
                state.lexicalBorrow->accessPath;
            const bool hit =
                update == ProofUpdate::ClearAtOrUnder
                    ? pathAtOrUnder(aliasPath, ultimate.path)
                    : (aliasPath.size() ==
                           ultimate.path.size() &&
                       pathOverlaps(aliasPath,
                                    ultimate.path));
            if (hit) {
                aliasNames.push_back(name);
            }
        }
        for (const std::string& name : aliasNames) {
            applyTo(name, PlacePath{});
            if (update == ProofUpdate::ClearAtOrUnder) {
                // The whole alias value may have changed
                // under the mutated prefix.
                const auto found = varStates.find(name);
                if (found != varStates.end()) {
                    found->second.provenAtMostOnePlaces =
                        PlaceSet{};
                    syncAtMostOneBool(found->second);
                }
            }
        }
    }
}

// The exact element count proven at a place (a
// root binding, a field container, a nested place):
// the ultimate owner's count at the composed path
// when the spelled root is an alias, else the
// spelled root's own at the spelled path
// (integrasi62 residual).
std::optional<size_t> exactCountAt(
    const std::unordered_map<std::string, TrackedVar>&
        varStates,
    const PlaceRef& place) {
    const auto lookup =
        [](const TrackedVar& state,
           const PlacePath& path)
        -> std::optional<size_t> {
        const auto& counts =
            *state.provenExactElementCounts;
        const auto found = counts.find(path);
        if (found != counts.end()) {
            return found->second;
        }
        // An every-element proof (`[]`) proves a
        // literal-index place, never the reverse.
        PlacePath generalized = path;
        for (std::string& segment : generalized) {
            if (isIndexSegment(segment)) {
                segment = "[]";
            }
        }
        if (generalized != path) {
            const auto every = counts.find(generalized);
            if (every != counts.end()) {
                return every->second;
            }
        }
        return std::nullopt;
    };
    for (const PlaceRef& ultimate :
         ultimatePlaces(varStates, place)) {
        const auto found =
            varStates.find(ultimate.rootName);
        if (found == varStates.end()) {
            continue;
        }
        if (const auto count =
                lookup(found->second, ultimate.path)) {
            return count;
        }
    }
    const auto found = varStates.find(place.rootName);
    if (found == varStates.end()) {
        return std::nullopt;
    }
    return lookup(found->second, place.path);
}

void setExactCountAt(
    std::unordered_map<std::string, TrackedVar>&
        varStates,
    const PlaceRef& place,
    std::optional<size_t> count) {
    const auto setOn = [&](const std::string& name,
                           const PlacePath& path) {
        const auto found = varStates.find(name);
        if (found == varStates.end()) {
            return;
        }
        auto& counts =
            found->second.provenExactElementCounts
                .mut();
        if (count.has_value()) {
            counts[path] = *count;
        } else {
            counts.erase(path);
        }
    };
    setOn(place.rootName, place.path);
    for (const PlaceRef& ultimate :
         ultimatePlaces(varStates, place)) {
        setOn(ultimate.rootName, ultimate.path);
    }
}

} // namespace

std::map<std::vector<std::string>, size_t>
OwnershipChecker::provenExactCountsOf(
    const Expr* expr) const {
    using Counts =
        std::map<std::vector<std::string>, size_t>;
    Counts counts;
    if (!expr) {
        return counts;
    }
    const auto prefixed =
        [](const Counts& inner,
           const std::vector<std::string>& prefix) {
            Counts out;
            for (const auto& [path, count] : inner) {
                std::vector<std::string> landed =
                    prefix;
                landed.insert(landed.end(),
                              path.begin(),
                              path.end());
                out[std::move(landed)] = count;
            }
            return out;
        };
    const auto intersect =
        [](Counts left, const Counts& right) {
            for (auto it = left.begin();
                 it != left.end();) {
                const auto found =
                    right.find(it->first);
                if (found == right.end() ||
                    found->second != it->second) {
                    it = left.erase(it);
                } else {
                    ++it;
                }
            }
            return left;
        };
    // An `Array[T, N]` value holds exactly N
    // elements by type, whatever its spelling.
    {
        const ResolvedType type =
            stripClaimView(typeOfExpr(expr));
        if (type.name == "Array" &&
            type.params.size() == 2 &&
            !type.params[1].name.empty() &&
            std::all_of(type.params[1].name.begin(),
                        type.params[1].name.end(),
                        [](char c) {
                            return c >= '0' && c <= '9';
                        })) {
            counts[{}] = static_cast<size_t>(
                std::stoul(type.params[1].name));
        }
    }
    if (const auto* array =
            dynamic_cast<const ArrayExpr*>(expr)) {
        if (array->isMap) {
            // A duplicate key drops an entry at
            // construction: only a single entry's
            // count is exact without a distinct-key
            // proof.
            if (array->elements.size() <= 2) {
                counts[{}] = array->elements.size() / 2;
            }
            return counts;
        }
        if (array->isSet) {
            if (array->elements.size() <= 1) {
                counts[{}] = array->elements.size();
            }
            return counts;
        }
        counts[{}] = array->elements.size();
        if (!array->elements.empty()) {
            // Every-element counts only where every
            // element agrees; literal-index counts
            // name their own element.
            Counts common = provenExactCountsOf(
                array->elements.front().get());
            for (size_t i = 0;
                 i < array->elements.size(); ++i) {
                const Counts inner =
                    provenExactCountsOf(
                        array->elements[i].get());
                const Counts landed = prefixed(
                    inner,
                    {"[" + std::to_string(i) + "]"});
                counts.insert(landed.begin(),
                              landed.end());
                if (i > 0) {
                    common = intersect(
                        std::move(common), inner);
                }
            }
            const Counts every =
                prefixed(common, {"[]"});
            counts.insert(every.begin(), every.end());
        }
        return counts;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        const auto found = varStates.find(ident->name);
        if (found != varStates.end()) {
            const Counts& bound =
                *found->second
                     .provenExactElementCounts;
            counts.insert(bound.begin(), bound.end());
        }
        return counts;
    }
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(expr)) {
        return provenExactCountsOf(
            borrow->target.get());
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(expr)) {
        const Counts object =
            provenExactCountsOf(member->object.get());
        for (const auto& [path, count] : object) {
            if (!path.empty() &&
                path.front() == member->member) {
                counts[std::vector<std::string>(
                    path.begin() + 1, path.end())] =
                    count;
            }
        }
        return counts;
    }
    if (const auto* index =
            dynamic_cast<const IndexExpr*>(expr)) {
        std::string segment = "[]";
        if (const auto* literal =
                dynamic_cast<const IntExpr*>(
                    index->index.get())) {
            segment = "[" + literal->value + "]";
        }
        const Counts object =
            provenExactCountsOf(index->object.get());
        for (const auto& [path, count] : object) {
            if (!path.empty() &&
                (path.front() == segment ||
                 path.front() == "[]")) {
                counts[std::vector<std::string>(
                    path.begin() + 1, path.end())] =
                    count;
            }
        }
        return counts;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const ShapeInitField& field :
             shape->fields) {
            const Counts landed = prefixed(
                provenExactCountsOf(field.value.get()),
                {field.name});
            counts.insert(landed.begin(),
                          landed.end());
        }
        return counts;
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (size_t i = 0; i < tuple->elements.size();
             ++i) {
            const Counts landed = prefixed(
                provenExactCountsOf(
                    tuple->elements[i].get()),
                {std::to_string(i)});
            counts.insert(landed.begin(),
                          landed.end());
        }
        return counts;
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        const auto* member =
            dynamic_cast<const MemberExpr*>(
                call->callee.get());
        if (member && call->args.empty() &&
            (member->member == "default" ||
             member->member == "new")) {
            const ResolvedType type = typeOfExpr(expr);
            if (type.name == "Map" ||
                type.name == "Set" ||
                type.name == "Queue" ||
                type.name == "Vec" ||
                type.name == "Arena" ||
                type.name == "Pool") {
                counts[{}] = 0;
            } else if (type.name == "Anchor") {
                counts[{}] = 1;
            }
            return counts;
        }
        if (member && member->member == "clone" &&
            call->args.empty()) {
            return provenExactCountsOf(
                member->object.get());
        }
        if (member && member->member == "span" &&
            call->args.empty()) {
            // A whole-collection span holds exactly
            // its source's elements.
            const Counts object = provenExactCountsOf(
                member->object.get());
            const auto root = object.find({});
            if (root != object.end()) {
                counts[{}] = root->second;
            }
            return counts;
        }
        // A one-payload wrapper carries its payload's
        // counts under the payload step.
        const ResolvedType type = typeOfExpr(expr);
        const bool wrapper =
            (dynamic_cast<const IdentExpr*>(
                 call->callee.get()) &&
             call->args.size() == 1 &&
             (type.name == "Maybe" ||
              type.name == "Result")) ||
            (member && member->member == "new" &&
             call->args.size() == 1 &&
             type.name == "Anchor");
        if (wrapper) {
            return prefixed(
                provenExactCountsOf(
                    call->args.front().get()),
                {"[]"});
        }
        return counts;
    }
    const auto branchTailCounts =
        [&](const BlockStmt* block) -> Counts {
        if (!block || block->statements.empty()) {
            return Counts{};
        }
        const auto* tail =
            dynamic_cast<const ExprStmt*>(
                block->statements.back().get());
        return tail ? provenExactCountsOf(
                          tail->expr.get())
                    : Counts{};
    };
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        return intersect(
            branchTailCounts(ifExpr->thenBlock.get()),
            branchTailCounts(ifExpr->elseBlock.get()));
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (pick->branches.empty()) {
            return counts;
        }
        Counts result = branchTailCounts(
            pick->branches.front().body.get());
        for (size_t i = 1; i < pick->branches.size();
             ++i) {
            result = intersect(
                std::move(result),
                branchTailCounts(
                    pick->branches[i].body.get()));
        }
        return result;
    }
    return counts;
}

std::optional<size_t>
OwnershipChecker::provenExactCountOf(
    const Expr* expr) const {
    const auto counts = provenExactCountsOf(expr);
    const auto found = counts.find({});
    if (found == counts.end()) {
        return std::nullopt;
    }
    return found->second;
}

void OwnershipChecker::updateAtMostOneProofForAssign(
    const Expr* target, const Expr* value,
    bool plainAssign) {
    const auto place = resolvePlaceRef(target);
    if (!place.has_value()) {
        return;
    }
    if (!plainAssign) {
        applyProofUpdate(varStates, *place,
                         ProofUpdate::ClearExact);
        return;
    }
    applyProofUpdate(varStates, *place,
                     ProofUpdate::ClearAtOrUnder);
    if (!value ||
        std::find(place->path.begin(), place->path.end(),
                  "[]") != place->path.end()) {
        // An unknown-index store names no single
        // element place to record proof on.
        return;
    }
    const PlaceSet valuePlaces =
        provenAtMostOnePlacesOf(value);
    const auto valueCounts =
        provenExactCountsOf(value);
    if (valuePlaces.empty() && valueCounts.empty()) {
        return;
    }
    std::vector<PlaceRef> landings{*place};
    for (const PlaceRef& ultimate :
         ultimatePlaces(varStates, *place)) {
        if (std::find(ultimate.path.begin(),
                      ultimate.path.end(),
                      "[]") == ultimate.path.end()) {
            landings.push_back(ultimate);
        }
    }
    for (const PlaceRef& landing : landings) {
        const auto found = varStates.find(landing.rootName);
        if (found == varStates.end()) {
            continue;
        }
        PlaceSet places = placesOfState(found->second);
        for (const PlacePath& valuePlace : valuePlaces) {
            PlacePath landed = landing.path;
            landed.insert(landed.end(),
                          valuePlace.begin(),
                          valuePlace.end());
            places.insert(std::move(landed));
        }
        found->second.provenAtMostOnePlaces =
            std::move(places);
        syncAtMostOneBool(found->second);
        // The assigned value's exact counts land at
        // the place (`shelf.bags = vec[]` proves the
        // field container empty, integrasi62
        // residual).
        if (!valueCounts.empty()) {
            auto& counts =
                found->second
                    .provenExactElementCounts.mut();
            for (const auto& [path, count] :
                 valueCounts) {
                PlacePath landed = landing.path;
                landed.insert(landed.end(),
                              path.begin(),
                              path.end());
                counts[std::move(landed)] = count;
            }
        }
    }
}

void OwnershipChecker::updateAtMostOneProofForCall(
    CallExpr* call) {
    if (!call) {
        return;
    }
    // Exact-count verdicts for this call node are
    // re-decided on every check of it (a loop second
    // pass reads the merged state, not the first
    // pass's proof).
    emptyingExtractionCalls.erase(call);
    boundResultOldHarmlessCalls.erase(call);
    for (auto it = preconditionDischargeCache.begin();
         it != preconditionDischargeCache.end();) {
        if (std::get<0>(it->first) == call) {
            it = preconditionDischargeCache.erase(it);
        } else {
            ++it;
        }
    }
    const auto method =
        resolveMethodSignature(call->callee.get());
    const auto* member =
        dynamic_cast<const MemberExpr*>(call->callee.get());
    const bool builtinMethod =
        method.has_value() && method->isBuiltin;

    // Owners a closure value may mutate when invoked:
    // active `ref mut` capture tokens tagged with the
    // closure binding's key.
    const auto clearCaptureOwners =
        [&](const Expr* calleePlace) {
            const auto place = resolvePlaceRef(calleePlace);
            if (!place.has_value()) {
                return;
            }
            const auto found =
                varStates.find(place->rootName);
            if (found == varStates.end() ||
                found->second.backendBindingKey.empty()) {
                return;
            }
            const std::string key =
                found->second.backendBindingKey;
            std::vector<PlaceRef> owners;
            for (const auto& [name, state] : varStates) {
                for (const BorrowToken& active :
                     state.activeBorrows) {
                    if (active.carrierBindingKey == key &&
                        active.viewKind == "ref mut") {
                        owners.push_back(PlaceRef{
                            name, active.accessPath});
                    }
                }
            }
            for (const PlaceRef& owner : owners) {
                applyProofUpdate(
                    varStates, owner,
                    ProofUpdate::ClearAtOrUnder);
            }
        };

    // A proven helper store/extraction target input:
    // its exact-count effect is the store's own
    // (growth +1, extraction -1, a bound insert into
    // a proven-empty container hands back `None`),
    // not the generic hand-off clear. Only a target
    // whose count is proven is decided here; every
    // other input keeps the generic rule below.
    std::set<size_t> countedInputs;
    {
        const FunctionSignature* signature =
            method.has_value()
                ? &method->function
                : resolveCallSignature(
                      call->callee.get());
        FnDecl* decl = nullptr;
        if (signature && !signature->identity.empty() &&
            !(method.has_value() && method->isBuiltin)) {
            const auto declIt =
                fnDeclsByIdentity.find(
                    signature->identity);
            if (declIt != fnDeclsByIdentity.end()) {
                decl = declIt->second;
            }
        }
        if (decl) {
            std::vector<Expr*> inputs;
            if (method.has_value() && member) {
                inputs.push_back(member->object.get());
            }
            for (auto& arg : call->args) {
                inputs.push_back(arg.get());
            }
            const auto countedTarget =
                [&](size_t targetInput,
                    const std::vector<std::string>&
                        innerPath)
                -> std::optional<PlaceRef> {
                if (targetInput >= inputs.size()) {
                    return std::nullopt;
                }
                auto place = resolvePlaceRef(
                    inputs[targetInput]);
                if (!place.has_value()) {
                    return std::nullopt;
                }
                // The proven container may sit inside
                // the handed place (`stash(bag, ref
                // mut shelf)` storing into
                // `shelf.bags`): compose the proof's
                // inner path with the spelled place.
                place->path.insert(place->path.end(),
                                   innerPath.begin(),
                                   innerPath.end());
                if (!exactCountAt(varStates, *place)
                         .has_value()) {
                    return std::nullopt;
                }
                return place;
            };
            if (const auto extraction =
                    proveHelperExtraction(decl);
                extraction.has_value() &&
                helperProofPreconditionsHold(
                    *extraction, inputs, call)) {
                if (const auto place = countedTarget(
                        extraction->targetParam,
                        extraction->path)) {
                    const size_t before =
                        *exactCountAt(varStates, *place);
                    const size_t after =
                        before == 0 ? 0 : before - 1;
                    if (extraction->countUnproven) {
                        // Another element stored into
                        // a parameter place beside the
                        // extraction: its count effect
                        // is not the extraction's own
                        // (integrasi62 audit).
                        setExactCountAt(
                            varStates, *place,
                            std::nullopt);
                    } else {
                        setExactCountAt(varStates, *place,
                                        after);
                        if (after == 0) {
                            emptyingExtractionCalls
                                .insert(call);
                        }
                    }
                    countedInputs.insert(
                        extraction->targetParam);
                }
            }
            for (size_t i = 0; i < inputs.size(); ++i) {
                const auto proof =
                    proveHelperStore(decl, i);
                if (!proof.has_value() ||
                    !helperProofPreconditionsHold(
                        *proof, inputs, call)) {
                    continue;
                }
                const auto place =
                    countedTarget(proof->targetParam,
                                  proof->path);
                if (!place.has_value() ||
                    countedInputs.count(
                        proof->targetParam)) {
                    continue;
                }
                const size_t before =
                    *exactCountAt(varStates, *place);
                if (proof->countUnproven) {
                    // Another element stored into a
                    // parameter place beside the value
                    // store: the count effect is not
                    // the value store's own, and its
                    // bound old element is not proven
                    // harmless by a proven-empty
                    // target (integrasi62 audit).
                    setExactCountAt(varStates, *place,
                                    std::nullopt);
                } else if (proof->handBackIncoming) {
                    // try_push may hand the element
                    // back: the count is unproven.
                    setExactCountAt(varStates, *place,
                                    std::nullopt);
                } else if (proof->handBackOld ||
                           proof->paramPlaceParam
                               .has_value()) {
                    if (before == 0) {
                        setExactCountAt(varStates,
                                        *place,
                                        size_t{1});
                        boundResultOldHarmlessCalls
                            .insert(call);
                    } else {
                        setExactCountAt(
                            varStates, *place,
                            std::nullopt);
                    }
                } else {
                    setExactCountAt(varStates, *place,
                                    before + 1);
                }
                countedInputs.insert(
                    proof->targetParam);
            }
        }
    }

    if (member) {
        if (const auto receiver =
                resolvePlaceRef(member->object.get())) {
            const std::string& name = member->member;
            const std::optional<size_t> before =
                exactCountAt(varStates, *receiver);
            if (builtinMethod) {
                if (name == "push" ||
                    name == "try_push" ||
                    name == "insert" || name == "alloc" ||
                    name == "try_alloc") {
                    // A bound insert into a proven-empty
                    // Map hands back `None`: no guard
                    // clones onto its result, so
                    // assigning over it stays exact.
                    // The replaced element of a
                    // `replace` at a literal index is
                    // the same when that element is
                    // known harmless (below).
                    const bool insertEmpty =
                        name == "insert" &&
                        before.has_value() &&
                        *before == 0;
                    applyProofUpdate(
                        varStates, *receiver,
                        ProofUpdate::ClearExact);
                    if ((name == "push" ||
                         name == "alloc") &&
                        before.has_value()) {
                        setExactCountAt(
                            varStates, *receiver,
                            *before + 1);
                    } else if (insertEmpty) {
                        setExactCountAt(
                            varStates, *receiver,
                            size_t{1});
                        if (method->receiverType.name ==
                            "Map") {
                            boundResultOldHarmlessCalls
                                .insert(call);
                        }
                    }
                } else if (name == "clear" ||
                           name == "reset") {
                    applyProofUpdate(
                        varStates, *receiver,
                        ProofUpdate::SetExact);
                    setExactCountAt(varStates, *receiver,
                                    size_t{0});
                } else if (method->receiverType.viewKind ==
                           "ref mut") {
                    // Shrinking and length-preserving
                    // builtins (pop/remove/truncate/
                    // replace/sort) keep the proof; any
                    // other mutating builtin ends it at
                    // and under the receiver place.
                    const bool keepsProof =
                        name == "pop" || name == "remove" ||
                        name == "swap_remove" ||
                        name == "truncate" ||
                        name == "replace" ||
                        name == "sort" ||
                        name == "sort_by" ||
                        name == "reverse" ||
                        name == "reserve" ||
                        name == "try_reserve" ||
                        name == "shrink_to_fit";
                    if (!keepsProof) {
                        applyProofUpdate(
                            varStates, *receiver,
                            ProofUpdate::ClearAtOrUnder);
                    } else if ((name == "pop" ||
                                name == "remove" ||
                                name == "swap_remove") &&
                               before.has_value()) {
                        const size_t after =
                            *before == 0
                                ? 0
                                : *before - 1;
                        setExactCountAt(
                            varStates, *receiver,
                            after);
                        if (after == 0) {
                            emptyingExtractionCalls
                                .insert(call);
                        }
                    } else if (name == "truncate") {
                        setExactCountAt(
                            varStates, *receiver,
                            std::nullopt);
                    } else if (name == "replace" &&
                               !call->args.empty()) {
                        // The replaced element at a
                        // literal index is known
                        // harmless: its whole shape is
                        // recorded harmless, so no
                        // guard clones onto the result.
                        const auto* literal =
                            dynamic_cast<const IntExpr*>(
                                call->args.front()
                                    .get());
                        const auto rootIt = varStates.find(
                            receiver->rootName);
                        if (literal &&
                            rootIt != varStates.end() &&
                            rootIt->second
                                .knownHarmlessPlaces
                                .has_value() &&
                            !method->receiverType
                                 .params.empty()) {
                            const PlaceSet& places =
                                *rootIt->second
                                     .knownHarmlessPlaces;
                            const std::function<bool(
                                PlacePath,
                                const ResolvedType&)>
                                wholly =
                                    [&](PlacePath path,
                                        const ResolvedType&
                                            type) -> bool {
                                if (places.count(path)) {
                                    return true;
                                }
                                if (type.name ==
                                        "Vec" ||
                                    type.name ==
                                        "Queue" ||
                                    type.name ==
                                        "Maybe" ||
                                    type.name ==
                                        "Anchor" ||
                                    type.name ==
                                        "Array") {
                                    path.push_back(
                                        "[]");
                                    return places
                                        .count(path);
                                }
                                if (type.name ==
                                    "Tuple") {
                                    for (size_t i = 0;
                                         i <
                                         type.params
                                             .size();
                                         ++i) {
                                        PlacePath next =
                                            path;
                                        next.push_back(
                                            std::to_string(
                                                i));
                                        if (!wholly(
                                                next,
                                                type.params
                                                    [i])) {
                                            return false;
                                        }
                                    }
                                    return !type.params
                                                .empty();
                                }
                                if (semantic) {
                                    if (const ShapeInfo*
                                            shape =
                                                semantic
                                                    ->lookupShapeForType(
                                                        type)) {
                                        for (const auto&
                                                 [fieldName,
                                                  fieldType] :
                                             shape
                                                 ->fields) {
                                            PlacePath
                                                next =
                                                    path;
                                            next.push_back(
                                                fieldName);
                                            if (!wholly(
                                                    next,
                                                    fieldType)) {
                                                return false;
                                            }
                                        }
                                        return !shape
                                                    ->fields
                                                    .empty();
                                    }
                                }
                                return false;
                            };
                            const ResolvedType element =
                                method->receiverType
                                    .params.front();
                            PlacePath literalPlace =
                                receiver->path;
                            literalPlace.push_back(
                                "[" + literal->value +
                                "]");
                            PlacePath everyPlace =
                                receiver->path;
                            everyPlace.push_back("[]");
                            if (wholly(literalPlace,
                                       element) ||
                                wholly(everyPlace,
                                       element)) {
                                boundResultOldHarmlessCalls
                                    .insert(call);
                            }
                        }
                    }
                }
            } else if (method.has_value()) {
                if (method->receiverType.viewKind ==
                        "ref mut" &&
                    !countedInputs.count(0)) {
                    applyProofUpdate(
                        varStates, *receiver,
                        ProofUpdate::ClearAtOrUnder);
                } else if (method->receiverType
                               .viewKind != "ref mut") {
                    // A shared-receiver method may still
                    // invoke a closure field capturing a
                    // proven collection mutably.
                    clearCaptureOwners(
                        member->object.get());
                }
            } else {
                // Calling a closure field/element: its
                // captures may mutate their owners.
                clearCaptureOwners(member->object.get());
            }
        }
    } else if (!resolveCallSignature(call->callee.get())) {
        // Calling a closure value (not a named fn).
        clearCaptureOwners(call->callee.get());
    }

    const size_t inputOffset =
        method.has_value() && member ? 1 : 0;
    for (size_t argIndex = 0;
         argIndex < call->args.size(); ++argIndex) {
        const auto& arg = call->args[argIndex];
        if (!arg) {
            continue;
        }
        if (const auto* closure =
                dynamic_cast<const ClosureExpr*>(
                    arg.get())) {
            if (!builtinMethod) {
                // The callee may invoke the literal,
                // whose mutated captures change length.
                for (const ClosureCapture& capture :
                     closure->captures) {
                    if (capture.isMutated) {
                        applyProofUpdate(
                            varStates,
                            PlaceRef{capture.name,
                                     PlacePath{}},
                            ProofUpdate::ClearAtOrUnder);
                    }
                }
            }
            continue;
        }
        const ResolvedType argType = typeOfExpr(arg.get());
        if (argType.viewKind == "ref") {
            continue;
        }
        const bool handedMutably =
            argType.viewKind == "ref mut" ||
            argType.isOwned();
        if (!handedMutably) {
            continue;
        }
        if (!countedInputs.count(argIndex +
                                 inputOffset)) {
            if (const auto place =
                    resolvePlaceRef(arg.get())) {
                applyProofUpdate(
                    varStates, *place,
                    ProofUpdate::ClearAtOrUnder);
            }
        }
        if (!builtinMethod &&
            typeContainsFnDeep(argType)) {
            clearCaptureOwners(arg.get());
        }
    }
}

} // namespace claw::frontend
