#include "semantic/type_checking/sema/sema_internal.h"

#include "frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

ResolvedType SemanticAnalyzer::analyzeIfExpr(IfExpr* ifExpr, const ResolvedType* expectedType, bool valueRequired) {
    ResolvedType type = makeUnknownType();
    const ResolvedType conditionType = analyzeExpr(ifExpr->condition.get());
    if (conditionType.isOpaqueExternal()) {
        reportError(ifExpr->condition.get(), opaqueExternalValueUseMessage(conditionType, "'if' condition"));
    } else if (!isConditionLike(conditionType)) {
        reportError(ifExpr->condition.get(), "'if' condition must be Bool, got " + conditionType.describe());
    }

    if (!ifExpr->elseBlock && valueRequired) {
        reportError(ifExpr, "'if' as a value requires an 'else' branch.");
    }

    if (!valueRequired) {
        enterSemanticScope();
        analyzeBlock(ifExpr->thenBlock.get());
        exitSemanticScope();
        if (ifExpr->elseBlock) {
            enterSemanticScope();
            analyzeBlock(ifExpr->elseBlock.get());
            exitSemanticScope();
        }
        type = makePlainType("Unit");
    } else {
        std::vector<ResolvedType> branchTypes;
        enterSemanticScope();
        branchTypes.push_back(analyzeBlockValue(ifExpr->thenBlock.get(), expectedType));
        exitSemanticScope();
        if (ifExpr->elseBlock) {
            enterSemanticScope();
            branchTypes.push_back(analyzeBlockValue(ifExpr->elseBlock.get(), expectedType));
            exitSemanticScope();
        }
        type = ifExpr->elseBlock
            ? unifyBranchTypes(ifExpr, branchTypes, expectedType, "if expression")
            : branchTypes.front();
        applyBlockTailType(ifExpr->thenBlock.get(), type);
        applyBlockTailType(ifExpr->elseBlock.get(), type);
        if (hasBorrowedStorageType(type) &&
            (blockTailReturnsBorrowFromOwnedTemporary(*this, ifExpr->thenBlock.get()) ||
             blockTailReturnsBorrowFromOwnedTemporary(*this, ifExpr->elseBlock.get()))) {
            reportError(
                ifExpr,
                "Borrowed view from a temporary owner cannot cross an `if` expression branch. Hint: keep the owner in a local variable before the branch, or use the view only inside each branch.");
        }
    }
    return type;
}

ResolvedType SemanticAnalyzer::analyzePickExpr(PickExpr* pickExpr, const ResolvedType* expectedType, bool valueRequired) {
    ResolvedType type = makeUnknownType();
    const ResolvedType pickedType = analyzeExpr(pickExpr->value.get());
    if (pickExpr->branches.empty()) {
        reportError(
            pickExpr,
            "A `pick` needs at least one branch. Hint: add a branch for each "
            "case, or the '_' catch-all branch to handle every value.");
    }
    if (pickedType.isOpaqueExternal()) {
        reportError(pickExpr->value.get(), opaqueExternalValueUseMessage(pickedType, "pick value"));
    }
    if (pickedType.name == "Tuple" && pickedType.isOwned() &&
        !dynamic_cast<IdentExpr*>(pickExpr->value.get())) {
        reportError(pickExpr->value.get(), "Pick over a temporary owned tuple is unsupported; bind it to a local first.");
    }
    const bool tupleValue = pickedType.name == "Tuple";

    const ChoiceInfo* choiceInfo = (pickedType.isUnknown() || pickedType.isOpaqueExternal())
        ? nullptr
        : lookupChoiceForType(pickedType);
    // A binding branch or '_' catch-all over a non-choice value is
    // irrefutable, so it proves exhaustiveness just like a full set of
    // choice variants.
    const bool irrefutableBranch = !pickedType.isUnknown() && !pickedType.isOpaqueExternal() &&
        std::any_of(pickExpr->branches.begin(), pickExpr->branches.end(),
                    [](const PickBranch& branch) {
                        return branch.tag == "_" ||
                            (!branch.tuplePattern && branch.bindings.empty() &&
                             startsWithLowercase(branch.tag));
                    });
    if (valueRequired && !choiceInfo && !tupleValue && !irrefutableBranch) {
        reportError(
            pickExpr,
            "A pick expression over " + pickedType.describe() +
                " needs an irrefutable branch to prove exhaustiveness. Hint: add a binding "
                "branch like `value { ... }` or the '_' catch-all.");
    }

    if (tupleValue) {
        bool tuplePatternSeen = false;
        bool wildcardSeen = false;
        bool bindingSeen = false;
        std::vector<ResolvedType> branchTypes;
        for (size_t branchIndex = 0; branchIndex < pickExpr->branches.size(); ++branchIndex) {
            auto& branch = pickExpr->branches[branchIndex];
            const bool bindingBranch =
                preparePickBindingBranch(branch, pickExpr->value.get(), pickedType);
            const bool isWildcard = branch.tag == "_";

            if (tuplePatternSeen) {
                reportError(branch.span, "Unreachable pick branch after an irrefutable tuple pattern.");
            }
            if (wildcardSeen) {
                if (bindingBranch || bindingSeen) {
                    reportError(branch.span, "Unreachable pick branch after an irrefutable binding or '_' catch-all branch.");
                } else if (isWildcard) {
                    reportError(branch.span, "Duplicate pick branch: _");
                } else {
                    reportError(branch.span, "Unreachable pick branch after the '_' catch-all branch.");
                }
            }

            if (isWildcard) {
                if (!bindingBranch && branchIndex + 1 != pickExpr->branches.size()) {
                    reportError(branch.span, "The '_' catch-all branch must be the last branch in a pick.");
                }
                if (!branch.bindings.empty()) {
                    reportError(branch.span, "The '_' catch-all branch cannot bind payload values.");
                }
                wildcardSeen = true;
                bindingSeen = bindingSeen || bindingBranch;
            }

            enterSemanticScope();
            if (branch.tuplePattern && !wildcardSeen) {
                if (analyzeTuplePickPattern(branch.tuplePattern.get(), pickedType, "value")) {
                    bindTuplePickPattern(branch.tuplePattern.get(), pickedType);
                } else {
                    for (const auto& binding : branch.bindings) {
                        defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                    }
                }
                tuplePatternSeen = true;
            } else if (branch.tuplePattern) {
                for (const auto& binding : branch.bindings) {
                    defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                }
            } else if (!isWildcard && !branch.tuplePattern && !wildcardSeen) {
                reportError(branch.span, "A pick over a tuple must use a tuple pattern, a binding name, or the '_' catch-all.");
            }

            if (valueRequired) {
                branchTypes.push_back(analyzeBlockValue(branch.body.get(), expectedType));
            } else {
                analyzeBlock(branch.body.get());
            }
            exitSemanticScope();
        }

        if (!wildcardSeen && !tuplePatternSeen) {
            reportError(pickExpr, "Non-exhaustive pick for tuple type '" + pickedType.describe() + "'.");
        }
        if (valueRequired) {
            type = unifyBranchTypes(pickExpr, branchTypes, expectedType, "pick expression");
            for (const auto& branch : pickExpr->branches) {
                applyBlockTailType(branch.body.get(), type);
            }
        } else {
            type = makePlainType("Unit");
        }
    } else {
    std::unordered_map<std::string, ResolvedType> choiceBindings;
    if (choiceInfo) {
        choiceBindings = buildTypeBindingsChecked(
            choiceInfo->typeParams,
            pickedType.params,
            "choice '" + pickedType.name + "'");
    }

    std::unordered_set<std::string> seenTags;
    bool wildcardSeen = false;
    bool bindingSeen = false;
    std::vector<ResolvedType> branchTypes;
    for (size_t branchIndex = 0; branchIndex < pickExpr->branches.size(); ++branchIndex) {
        auto& branch = pickExpr->branches[branchIndex];
        const bool bindingBranch =
            preparePickBindingBranch(branch, pickExpr->value.get(), pickedType);
        const bool isWildcard = branch.tag == "_";
        if (isWildcard) {
            if (wildcardSeen && (bindingBranch || bindingSeen)) {
                reportError(branch.span, "Unreachable pick branch after an irrefutable binding or '_' catch-all branch.");
            } else if (wildcardSeen) {
                reportError(branch.span, "Duplicate pick branch: _");
            }
            if (!bindingBranch && branchIndex + 1 != pickExpr->branches.size()) {
                reportError(branch.span, "The '_' catch-all branch must be the last branch in a pick.");
            }
            if (!branch.bindings.empty()) {
                reportError(branch.span, "The '_' catch-all branch cannot bind payload values.");
            }
            wildcardSeen = true;
            bindingSeen = bindingSeen || bindingBranch;
        } else if (wildcardSeen) {
            reportError(branch.span, "Unreachable pick branch after the '_' catch-all branch.");
        } else if (branch.tuplePattern) {
            // The non-tuple path below reports the value/pattern mismatch.
        } else if (!seenTags.insert(branch.tag).second) {
            reportError(branch.span, "Duplicate pick branch: " + branch.tag);
        }

        enterSemanticScope();
        if (branch.tuplePattern) {
            analyzeTuplePickPattern(branch.tuplePattern.get(), pickedType, "value");
            for (const auto& binding : branch.bindings) {
                defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
            }
        } else if (choiceInfo && isWildcard) {
            for (const auto& binding : branch.bindings) {
                defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
            }
        } else if (choiceInfo && !wildcardSeen) {
            const auto variantIt = choiceInfo->variants.find(branch.tag);
            if (variantIt == choiceInfo->variants.end()) {
                reportError(branch.span, "Unknown choice variant '" + branch.tag + "' for type '" + pickedType.name + "'. Hint: a name in a choice `pick` must be a variant of '" + pickedType.name + "'; use the '_' catch-all branch to handle every remaining value.");
            } else {
                const auto& payloadTypes = variantIt->second.payloadTypes;
                branch.bindingKeys.resize(branch.bindings.size());
                if (payloadTypes.size() != branch.bindings.size()) {
                    reportError(
                        branch.span,
                        "Branch '" + branch.tag + "' expects " + std::to_string(payloadTypes.size()) +
                            (payloadTypes.size() == 1 ? " binding, got " : " bindings, got ") + std::to_string(branch.bindings.size()));
                }
                for (size_t i = 0; i < branch.bindings.size(); ++i) {
                    const ResolvedType payloadType = i < payloadTypes.size()
                        ? substituteType(payloadTypes[i], choiceBindings)
                        : makeUnknownType();
                    defineVariable(
                        branch.bindings[i],
                        payloadType,
                        false,
                        "Duplicate pick binding: " + branch.bindings[i],
                        branch.span,
                        std::nullopt,
                        nullptr,
                        &branch.bindingKeys[i]);
                }
            }
        } else {
            for (const auto& binding : branch.bindings) {
                defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
            }
        }

        if (valueRequired) {
            branchTypes.push_back(analyzeBlockValue(branch.body.get(), expectedType));
        } else {
            analyzeBlock(branch.body.get());
        }
        exitSemanticScope();
    }

    if (choiceInfo && !wildcardSeen && seenTags.size() != choiceInfo->variantOrder.size()) {
        reportError(pickExpr, "Non-exhaustive pick for choice type '" + pickedType.name + "'.");
    }

    if (valueRequired) {
        type = unifyBranchTypes(pickExpr, branchTypes, expectedType, "pick expression");
        for (const auto& branch : pickExpr->branches) {
            applyBlockTailType(branch.body.get(), type);
        }
    } else {
        type = makePlainType("Unit");
    }
    }
    if (valueRequired && hasBorrowedStorageType(type) &&
        std::any_of(pickExpr->branches.begin(), pickExpr->branches.end(), [&](const PickBranch& branch) {
            return blockTailReturnsBorrowFromOwnedTemporary(*this, branch.body.get());
        })) {
        reportError(
            pickExpr,
            "Borrowed view from a temporary owner cannot cross a `pick` expression branch. Hint: keep the owner in a local variable before the `pick`, or use the view only within each branch.");
    }
    return type;
}

} // namespace claw::frontend
