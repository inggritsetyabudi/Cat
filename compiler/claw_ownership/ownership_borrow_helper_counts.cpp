// Helper-store proof local exact counts
// (integrasi62 residual): the counted-place
// grammar beside the store proof walk in
// ownership_borrow_helper_store_proof.cpp. A
// local place's exact element count is proven
// from literals, Array types, counted operations
// and branch agreement in the helper body alone;
// a side expression ends the counts it could
// mutate, and literal scan item/index values
// decide plain conditions while unrolling.
#include "claw_ownership/ownership_borrow_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace claw::frontend::ownership_detail {

// Local exact-count helpers (integrasi62
// residual): counts keyed by root name plus
// place path, proven from literals and counted
// operations in this body alone.
void helperEraseCountsAtUnder(
    HelperCountMap& counts,
    const std::vector<std::string>& key) {
    for (auto it = counts.begin();
         it != counts.end();) {
        bool under =
            it->first.size() >= key.size();
        for (size_t i = 0;
             under && i < key.size(); ++i) {
            under = it->first[i] == key[i] ||
                (key[i] == "[]" &&
                 it->first[i].size() >= 2 &&
                 it->first[i].front() == '[');
        }
        if (under) {
            it = counts.erase(it);
        } else {
            ++it;
        }
    }
}
HelperCountMap helperLocalCountsOf(
    const Expr* expr,
    const HelperCountMap& stateCounts,
    const std::function<ResolvedType(const Expr*)>&
        typeOf) {
    HelperCountMap counts;
    if (!expr) {
        return counts;
    }
    const auto prefixed =
        [](const HelperCountMap& inner,
           const std::vector<std::string>& prefix) {
            HelperCountMap out;
            for (const auto& [path, count] :
                 inner) {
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
        [](HelperCountMap left, const HelperCountMap& right) {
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
    {
        const ResolvedType type =
            typeOf(expr);
        if (type.name == "Array" &&
            type.params.size() == 2 &&
            !type.params[1].name.empty() &&
            std::all_of(
                type.params[1].name.begin(),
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
            if (array->elements.size() <= 2) {
                counts[{}] =
                    array->elements.size() / 2;
            }
            return counts;
        }
        if (array->isSet) {
            if (array->elements.size() <= 1) {
                counts[{}] =
                    array->elements.size();
            }
            return counts;
        }
        counts[{}] = array->elements.size();
        if (!array->elements.empty()) {
            HelperCountMap common = helperLocalCountsOf(
                array->elements.front().get(), stateCounts, typeOf);
            for (size_t i = 0;
                 i < array->elements.size();
                 ++i) {
                const HelperCountMap inner =
                    helperLocalCountsOf(
                        array->elements[i].get(), stateCounts, typeOf);
                const HelperCountMap landed = prefixed(
                    inner,
                    {"[" + std::to_string(i) +
                     "]"});
                counts.insert(landed.begin(),
                              landed.end());
                if (i > 0) {
                    common = intersect(
                        std::move(common), inner);
                }
            }
            const HelperCountMap every =
                prefixed(common, {"[]"});
            counts.insert(every.begin(),
                          every.end());
        }
        return counts;
    }
    if (const auto place =
            placeRootAndPath(expr)) {
        std::vector<std::string> key{
            place->first};
        key.insert(key.end(),
                   place->second.begin(),
                   place->second.end());
        for (const auto& [path, count] :
             stateCounts) {
            if (path.size() >= key.size() &&
                std::equal(key.begin(),
                           key.end(),
                           path.begin())) {
                counts[std::vector<std::string>(
                    path.begin() +
                        static_cast<
                            std::ptrdiff_t>(
                            key.size()),
                    path.end())] = count;
            }
        }
        return counts;
    }
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(
                expr)) {
        return helperLocalCountsOf(borrow->target.get(), stateCounts, typeOf);
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(
                expr)) {
        for (const ShapeInitField& field :
             shape->fields) {
            const HelperCountMap landed = prefixed(
                helperLocalCountsOf(field.value.get(), stateCounts, typeOf),
                {field.name});
            counts.insert(landed.begin(),
                          landed.end());
        }
        return counts;
    }
    if (const auto* tuple =
            dynamic_cast<const TupleExpr*>(expr)) {
        for (size_t i = 0;
             i < tuple->elements.size(); ++i) {
            const HelperCountMap landed = prefixed(
                helperLocalCountsOf(
                    tuple->elements[i].get(), stateCounts, typeOf),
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
            const ResolvedType type =
                typeOf(expr);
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
        if (member &&
            (member->member == "clone" ||
             member->member == "span") &&
            call->args.empty()) {
            return helperLocalCountsOf(
                member->object.get(), stateCounts, typeOf);
        }
        const ResolvedType type = typeOf(expr);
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
                helperLocalCountsOf(
                    call->args.front().get(), stateCounts, typeOf),
                {"[]"});
        }
        return counts;
    }
    const auto branchTail =
        [&](const BlockStmt* block) -> HelperCountMap {
        if (!block || block->statements.empty()) {
            return HelperCountMap{};
        }
        const auto* tail =
            dynamic_cast<const ExprStmt*>(
                block->statements.back().get());
        return tail ? helperLocalCountsOf(
                          tail->expr.get(), stateCounts, typeOf)
                    : HelperCountMap{};
    };
    if (const auto* ifExpr =
            dynamic_cast<const IfExpr*>(expr)) {
        return intersect(
            branchTail(ifExpr->thenBlock.get()),
            branchTail(ifExpr->elseBlock.get()));
    }
    if (const auto* pick =
            dynamic_cast<const PickExpr*>(expr)) {
        if (pick->branches.empty()) {
            return counts;
        }
        HelperCountMap result = branchTail(
            pick->branches.front().body.get());
        for (size_t i = 1;
             i < pick->branches.size(); ++i) {
            result = intersect(
                std::move(result),
                branchTail(
                    pick->branches[i].body.get()));
        }
        return result;
    }
    return counts;
}
// Counted length effect of one builtin/helper
// operation at a local place key.
void helperApplyCountEffect(
    HelperCountMap& counts,
    const std::vector<std::string>& key,
    const std::string& effect) {
    const auto found =
        counts.find(key);
    const std::optional<size_t> before =
        found == counts.end()
            ? std::nullopt
            : std::optional<size_t>(
                  found->second);
    helperEraseCountsAtUnder(counts, key);
    if (!before.has_value()) {
        if (effect == "clear") {
            counts[key] = 0;
        }
        return;
    }
    if (effect == "grow") {
        counts[key] = *before + 1;
    } else if (effect == "shrink") {
        counts[key] =
            *before == 0 ? 0 : *before - 1;
    } else if (effect == "insert") {
        if (*before == 0) {
            counts[key] = 1;
        }
    } else if (effect == "clear") {
        counts[key] = 0;
    } else if (effect == "keep") {
        counts[key] = *before;
    }
    // "unknown" (try_push hand-back, an
    // uncounted mutation) leaves no count.
}
// A side expression may mutate a counted local
// place through a user method receiver, a plain
// `fn` owned argument, or a registered side
// closure's captures: end those counts. Header
// reads and println/print arguments read only.
void helperEraseSideEffects(
    const Expr* expr, HelperCountMap& counts,
    std::set<std::vector<std::string>>* mutated,
    const std::map<std::string,
                   std::set<std::string>>&
        sideClosureCaptures,
    const std::function<const FunctionSignature*(
        const Expr*)>& resolveCall,
    const std::function<std::optional<
        MethodSignature>(const Expr*)>&
        resolveMethod) {
    if (!expr) {
        return;
    }
    const auto eraseAt =
        [&](const std::vector<std::string>& key) {
            helperEraseCountsAtUnder(counts, key);
            if (mutated) {
                mutated->insert(key);
            }
        };
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        const auto* calleeIdent =
            dynamic_cast<const IdentExpr*>(
                call->callee.get());
        const auto* member =
            dynamic_cast<const MemberExpr*>(
                call->callee.get());
        const bool headerRead =
            member &&
            (member->member == "len" || member->member == "chars_count" ||
             member->member == "is_empty" ||
             member->member == "capacity");
        const bool printCall =
            calleeIdent &&
            (calleeIdent->name == "println" ||
             calleeIdent->name == "print");
        if (calleeIdent) {
            const auto captures =
                sideClosureCaptures.find(
                    calleeIdent->name);
            if (captures !=
                sideClosureCaptures.end()) {
                for (const std::string& name :
                     captures->second) {
                    eraseAt({name});
                }
            } else if (!printCall &&
                       resolveCall(
                           call->callee.get())) {
                for (const auto& arg :
                     call->args) {
                    if (const auto place =
                            placeRootAndPath(
                                arg.get())) {
                        std::vector<std::string>
                            key{place->first};
                        key.insert(
                            key.end(),
                            place->second
                                .begin(),
                            place->second.end());
                        helperEraseCountsAtUnder(
                            counts, key);
                    }
                }
            }
        }
        if (member && !headerRead) {
            const auto methodSig =
                resolveMethod(
                    call->callee.get());
            // A mutating builtin receiver in a
            // side position (`pick xs.pop()`
            // as a scrutinee, integrasi64
            // residual) ends the place's count
            // and entry value exactly as a user
            // method receiver does: the counted
            // arms classify their own stores,
            // but a side pop/clear/reset is
            // only seen here.
            static const std::unordered_set<
                std::string>
                mutatingBuiltins = {
                    "pop", "remove", "clear",
                    "reset", "insert", "replace",
                    "push", "try_push", "alloc",
                    "try_alloc"};
            if (methodSig.has_value() &&
                (!methodSig->isBuiltin ||
                 mutatingBuiltins.count(
                     member->member))) {
                if (const auto place =
                        placeRootAndPath(
                            member->object
                                .get())) {
                    std::vector<std::string> key{
                        place->first};
                    key.insert(
                        key.end(),
                        place->second.begin(),
                        place->second.end());
                    eraseAt(key);
                }
            }
        }
        helperEraseSideEffects(call->callee.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        for (const auto& arg : call->args) {
            helperEraseSideEffects(arg.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        }
        return;
    }
    if (const auto* member =
            dynamic_cast<const MemberExpr*>(
                expr)) {
        helperEraseSideEffects(member->object.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
    } else if (const auto* index =
                   dynamic_cast<const IndexExpr*>(
                       expr)) {
        helperEraseSideEffects(index->object.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        helperEraseSideEffects(index->index.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
    } else if (const auto* borrow =
                   dynamic_cast<const BorrowExpr*>(
                       expr)) {
        helperEraseSideEffects(borrow->target.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
    } else if (const auto* unary =
                   dynamic_cast<const UnaryExpr*>(
                       expr)) {
        helperEraseSideEffects(unary->operand.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
    } else if (const auto* binary =
                   dynamic_cast<const BinaryExpr*>(
                       expr)) {
        helperEraseSideEffects(binary->left.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        helperEraseSideEffects(binary->right.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
    } else if (const auto* tuple =
                   dynamic_cast<const TupleExpr*>(
                       expr)) {
        for (const auto& element :
             tuple->elements) {
            helperEraseSideEffects(element.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        }
    } else if (const auto* array =
                   dynamic_cast<const ArrayExpr*>(
                       expr)) {
        for (const auto& element :
             array->elements) {
            helperEraseSideEffects(element.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        }
    } else if (const auto* shape =
                   dynamic_cast<
                       const ShapeInitExpr*>(
                       expr)) {
        for (const ShapeInitField& field :
             shape->fields) {
            helperEraseSideEffects(field.value.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
        }
    } else if (const auto* fstring =
                   dynamic_cast<
                       const FStringExpr*>(expr)) {
        for (const auto& part : fstring->parts) {
            if (part.expr) {
                helperEraseSideEffects(part.expr.get(), counts, mutated, sideClosureCaptures, resolveCall, resolveMethod);
            }
        }
    }
    // Branch/closure bodies are judged by their
    // own walk; a side branch's statements erase
    // through classifyExpr's side arm below.
}
// Literal integer/condition evaluation over the
// scan item/index bindings known while
// unrolling: only plain arithmetic and
// comparisons of literals decide.
std::optional<long long> helperEvalLiteralInt(
    const Expr* expr,
    const std::map<std::string, long long>&
        literalBindings) {
    if (!expr) {
        return std::nullopt;
    }
    if (const auto* literal =
            dynamic_cast<const IntExpr*>(expr)) {
        try {
            size_t used = 0;
            const long long value =
                std::stoll(literal->value, &used);
            if (used == literal->value.size()) {
                return value;
            }
        } catch (...) {
        }
        return std::nullopt;
    }
    if (const auto* ident =
            dynamic_cast<const IdentExpr*>(expr)) {
        const auto found =
            literalBindings.find(ident->name);
        if (found != literalBindings.end()) {
            return found->second;
        }
        return std::nullopt;
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr);
        unary && unary->op == "-") {
        const auto inner =
            helperEvalLiteralInt(unary->operand.get(), literalBindings);
        if (inner.has_value()) {
            return -*inner;
        }
        return std::nullopt;
    }
    if (const auto* binary =
            dynamic_cast<const BinaryExpr*>(expr)) {
        const auto left =
            helperEvalLiteralInt(binary->left.get(), literalBindings);
        const auto right =
            helperEvalLiteralInt(binary->right.get(), literalBindings);
        if (!left.has_value() ||
            !right.has_value()) {
            return std::nullopt;
        }
        if (binary->op == "+") {
            return *left + *right;
        }
        if (binary->op == "-") {
            return *left - *right;
        }
        if (binary->op == "*") {
            return *left * *right;
        }
    }
    return std::nullopt;
}
std::optional<bool> helperEvalLiteralCondition(
    const Expr* expr,
    const std::map<std::string, long long>&
        literalBindings) {
    if (!expr) {
        return std::nullopt;
    }
    if (const auto* boolean =
            dynamic_cast<const BoolExpr*>(expr)) {
        return boolean->value;
    }
    if (const auto* unary =
            dynamic_cast<const UnaryExpr*>(expr);
        unary && unary->op == "!") {
        const auto inner = helperEvalLiteralCondition(
            unary->operand.get(), literalBindings);
        if (inner.has_value()) {
            return !*inner;
        }
        return std::nullopt;
    }
    if (const auto* binary =
            dynamic_cast<const BinaryExpr*>(expr)) {
        if (binary->op == "&&" ||
            binary->op == "||") {
            const auto left =
                helperEvalLiteralCondition(
                    binary->left.get(), literalBindings);
            const auto right =
                helperEvalLiteralCondition(
                    binary->right.get(), literalBindings);
            if (left.has_value() &&
                right.has_value()) {
                return binary->op == "&&"
                    ? (*left && *right)
                    : (*left || *right);
            }
            return std::nullopt;
        }
        const auto left =
            helperEvalLiteralInt(binary->left.get(), literalBindings);
        const auto right =
            helperEvalLiteralInt(binary->right.get(), literalBindings);
        if (!left.has_value() ||
            !right.has_value()) {
            return std::nullopt;
        }
        if (binary->op == "==") {
            return *left == *right;
        }
        if (binary->op == "!=") {
            return *left != *right;
        }
        if (binary->op == "<") {
            return *left < *right;
        }
        if (binary->op == "<=") {
            return *left <= *right;
        }
        if (binary->op == ">") {
            return *left > *right;
        }
        if (binary->op == ">=") {
            return *left >= *right;
        }
    }
    return std::nullopt;
}

} // namespace claw::frontend::ownership_detail
