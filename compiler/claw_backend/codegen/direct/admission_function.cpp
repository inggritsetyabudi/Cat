#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <set>
#include <utility>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

namespace {

// A payload/item binding holds an address when it is a borrow
// (ref T) or an inline Pool[T, N]: Pool methods need the owner's
// storage address, so the builder spills the binding to a stack
// slot instead of carrying a detached SSA copy.
bool binding_is_address(const DirectProgram& program, std::string_view type) {
    if (is_direct_ref_type(normalize_direct_type(type))) {
        return true;
    }
    const auto resolved = resolve_direct_type(program, type);
    return resolved.has_value() && resolved->kind == DirectTypeKind::Pool;
}

} // namespace

void validate_function(const DirectProgram& program, const LirFunction& function) {
    FunctionContext context{program, function};
    context.block_label = "<signature>";

    if (!function.typeParams.empty()) {
        // Backstop: monomorphize_direct_program instantiates or
        // drops every template before admission, so a template
        // here means the transform was bypassed. Reject by name
        // instead of emitting one shared body.
        reject_admission(
            "function '" + function.name +
            "' is a generic template and is not supported by the "
            "native backend yet: generic monomorphization lowering "
            "instantiates called templates before admission, so an "
            "uninstantiated template never lowers as one shared "
            "body (frontend tracking only).");
    }

    if (function.linkage.linkage != LinkageKind::Internal &&
        function.linkage.linkage != LinkageKind::Shared) {
        reject_admission("function '" + function.name +
            "' linkage is not supported by the native backend yet (only internal/shared).");
    }
    if (function.linkage.symbol.empty() || function.linkage.symbol == "main" ||
        starts_with(function.linkage.symbol, "claw.runtime.") ||
        starts_with(function.linkage.symbol, "llvm.")) {
        reject_admission("function '" + function.name + "' symbol '" + function.linkage.symbol +
            "' collides with the direct native entry/runtime symbols.");
    }
    // A `ref Array[T, N]` return is admitted: it carries the
    // owner's address (direct_ref_inline_is_address), exactly like
    // a `ref Array` parameter, so the caller's view reaches the
    // owner's elements and owned elements drop once, with the
    // owner. Sema/ownership prove the view derives from a
    // borrowed parameter and keep the owner borrowed while the
    // returned view is live; a `ref mut` return stays rejected
    // in sema (CAT0114).
    require_admitted_type(context, function.returnType, "return");
    const std::string return_type = normalize_direct_type(function.returnType);
    const bool return_pass_ok = return_type == "Unit"
        ? (function.returnPassKind == AbiPassKind::Void ||
           function.returnPassKind == AbiPassKind::Scalar ||
           function.returnPassKind == AbiPassKind::Direct)
        : (function.returnPassKind == AbiPassKind::Scalar ||
           function.returnPassKind == AbiPassKind::Direct ||
           function.returnPassKind == AbiPassKind::Indirect ||
           function.returnPassKind == AbiPassKind::Borrow);
    if (!return_pass_ok) {
        reject_admission("function '" + function.name +
            "' has an unknown return passing convention, so the native backend cannot compile it.");
    }
    for (const LirParam& param : function.params) {
        require_admitted_type(context, param.type, "parameter");
        // A `ref Array[T, N]` / `ref mut Array[T, N]` parameter is
        // admitted: direct_param_is_address passes the owner's
        // address (inline storage, like Pool), so index/scan/span/
        // store/replace reach the caller's elements. Returning a
        // ref Array passes the same address back (above).
        // A Unit parameter is a stored zero-size value ([0 x i8]
        // by value); its layout pass kind is Void.
        if (param.passKind != AbiPassKind::Scalar && param.passKind != AbiPassKind::Direct &&
            param.passKind != AbiPassKind::Indirect && param.passKind != AbiPassKind::Borrow &&
            !(normalize_direct_type(param.type) == "Unit" &&
              param.passKind == AbiPassKind::Void)) {
            reject_admission("function '" + function.name + "' parameter '" + param.name +
                "' has an unknown passing convention, so the native backend cannot compile it.");
        }
        const bool param_is_address = direct_param_is_address(program, param);
        const std::string param_identity =
            binding_identity(param.bindingKey, param.name);
        register_definition(
            context, param_identity,
            Definition{
                Definition::Kind::Param, normalize_direct_type(param.type), 0, 0,
                param_is_address},
            "parameter '" + param.name + "'");
        context.defined_so_far.insert(param_identity);
    }
    if (function.blocks.empty()) {
        reject_admission("function '" + function.name + "' has no blocks.");
    }

    std::unordered_map<std::string, std::size_t>& block_indices = context.block_indices;
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        const LirBlock& block = function.blocks[i];
        context.block_label = block.label;
        context.block_index = i;
        context.inst_span = block.span;
        if (block.label.empty() || starts_with(block.label, "<unresolved")) {
            reject_admission(context.where() + ": placeholder block label '" +
                block.label + "'.");
        }
        // A raw region is admitted as a block: `raw { }` is the
        // auditable fence a `foreign c` call must live inside (PRD
        // section 22.6), and every instruction in it still passes the
        // ordinary admission validation below, so the region admits
        // only what the safe surface admits plus the foreign scalar
        // call it fences. Legacy raw-only contracts and raw handle
        // types stay rejected by name in their own validators.
        if (!block_indices.emplace(block.label, i).second) {
            reject_admission(context.where() + ": duplicate block label '" +
                block.label + "'.");
        }
    }
    if (!function.blocks.front().predecessors.empty()) {
        reject_admission("function '" + function.name + "' entry block declares predecessors.");
    }
    for (const LirBlock& block : function.blocks) {
        std::unordered_set<std::string> seen_predecessors;
        for (const std::string& predecessor : block.predecessors) {
            if (!block_indices.contains(predecessor)) {
                reject_admission("function '" + function.name + "' block '" + block.label +
                    "' declares unknown predecessor '" + predecessor + "'.");
            }
            if (!seen_predecessors.insert(predecessor).second) {
                reject_admission("function '" + function.name + "' block '" + block.label +
                    "' declares predecessor '" + predecessor + "' twice.");
            }
        }
    }

    // Control edges first: terminator placement, targets, fallthrough rule
    // replicated from the text emitter, then declared predecessors must
    // equal the computed predecessor set.
    context.successor_edges.assign(function.blocks.size(), {});
    std::vector<std::set<std::size_t>> computed_predecessors(function.blocks.size());
    const auto add_edge = [&](std::size_t from, const std::string& target_label) {
        const auto found = block_indices.find(target_label);
        if (found == block_indices.end()) {
            reject_admission("function '" + function.name + "' block '" +
                function.blocks[from].label + "' branches to unknown label '" + target_label + "'.");
        }
        if (starts_with(target_label, "<unresolved")) {
            reject_admission("function '" + function.name + "' block '" +
                function.blocks[from].label + "' branches to placeholder label '" +
                target_label + "'.");
        }
        context.successor_edges[from].push_back(found->second);
        computed_predecessors[found->second].insert(from);
    };
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        const LirBlock& block = function.blocks[i];
        bool has_terminator = false;
        for (std::size_t j = 0; j < block.insts.size(); ++j) {
            if (const auto* try_inst = std::get_if<LirTryInst>(&block.insts[j]);
                try_inst != nullptr && try_inst->successLabel.empty()) {
                add_edge(i, try_inst->failLabel);
                continue;
            }
            if (const auto* bounds = std::get_if<LirBoundsCheckInst>(&block.insts[j])) {
                add_edge(i, bounds->failLabel);
                continue;
            }
            if (!is_terminator_inst(block.insts[j])) {
                continue;
            }
            if (j + 1 != block.insts.size()) {
                reject_admission("function '" + function.name + "' block '" + block.label +
                    "' has a terminator in the middle of the block.");
            }
            has_terminator = true;
            if (const auto* branch = std::get_if<LirBranchInst>(&block.insts[j])) {
                add_edge(i, branch->trueLabel);
                add_edge(i, branch->falseLabel);
            } else if (const auto* go = std::get_if<LirGotoInst>(&block.insts[j])) {
                add_edge(i, go->targetLabel);
            } else if (const auto* break_inst = std::get_if<LirBreakInst>(&block.insts[j])) {
                add_edge(i, break_inst->targetLabel);
            } else if (const auto* continue_inst = std::get_if<LirContinueInst>(&block.insts[j])) {
                add_edge(i, continue_inst->targetLabel);
            } else if (const auto* switch_inst = std::get_if<LirSwitchInst>(&block.insts[j])) {
                for (const LirSwitchCase& item : switch_inst->cases) {
                    if (item.tag != "_") {
                        add_edge(i, item.targetLabel);
                    }
                }
                add_edge(i, switch_inst->defaultLabel);
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&block.insts[j])) {
                if (!try_inst->successLabel.empty()) {
                    add_edge(i, try_inst->successLabel);
                }
                add_edge(i, try_inst->failLabel);
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&block.insts[j])) {
                add_edge(i, iter->bodyLabel);
                add_edge(i, iter->exitLabel);
            }
        }
        if (!has_terminator && i + 1 < function.blocks.size()) {
            const auto& next_predecessors = function.blocks[i + 1].predecessors;
            if (std::find(next_predecessors.begin(), next_predecessors.end(), block.label) !=
                next_predecessors.end()) {
                add_edge(i, function.blocks[i + 1].label);
            }
        }
    }
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        std::set<std::size_t> declared;
        for (const std::string& predecessor : function.blocks[i].predecessors) {
            declared.insert(block_indices.at(predecessor));
        }
        if (declared != computed_predecessors[i]) {
            reject_admission("function '" + function.name + "' block '" +
                function.blocks[i].label +
                "' declared predecessors do not match its control-flow predecessors.");
        }
    }

    // Reachability and dominators for SSA use checks.
    context.reachable_blocks.assign(function.blocks.size(), false);
    std::vector<std::size_t> worklist = {0};
    context.reachable_blocks[0] = true;
    while (!worklist.empty()) {
        const std::size_t current = worklist.back();
        worklist.pop_back();
        for (const std::size_t successor : context.successor_edges[current]) {
            if (!context.reachable_blocks[successor]) {
                context.reachable_blocks[successor] = true;
                worklist.push_back(successor);
            }
        }
    }
    context.dominators.assign(function.blocks.size(), {});
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        if (!context.reachable_blocks[i]) {
            continue;
        }
        if (i == 0) {
            context.dominators[i] = {0};
        } else {
            for (std::size_t j = 0; j < function.blocks.size(); ++j) {
                if (context.reachable_blocks[j]) {
                    context.dominators[i].insert(j);
                }
            }
        }
    }
    bool dominators_changed = true;
    while (dominators_changed) {
        dominators_changed = false;
        for (std::size_t i = 1; i < function.blocks.size(); ++i) {
            if (!context.reachable_blocks[i]) {
                continue;
            }
            std::set<std::size_t> next;
            bool first_predecessor = true;
            for (const std::size_t predecessor : computed_predecessors[i]) {
                if (!context.reachable_blocks[predecessor]) {
                    continue;
                }
                if (first_predecessor) {
                    next = context.dominators[predecessor];
                    first_predecessor = false;
                } else {
                    std::set<std::size_t> intersection;
                    std::set_intersection(
                        next.begin(), next.end(),
                        context.dominators[predecessor].begin(),
                        context.dominators[predecessor].end(),
                        std::inserter(intersection, intersection.begin()));
                    next = std::move(intersection);
                }
            }
            next.insert(i);
            if (next != context.dominators[i]) {
                context.dominators[i] = std::move(next);
                dominators_changed = true;
            }
        }
    }

    // A payload/scan binding identity must not collide with an existing
    // definition: admission and builder would resolve the name to
    // different values. Same-name bindings in disjoint arms carry
    // distinct identities (or resolve by dominance) and stay legal.
    std::vector<std::pair<std::string, Definition>> pending_bindings;
    const auto add_binding_definition =
        [&](const std::string& identity, Definition definition) {
            pending_bindings.emplace_back(identity, std::move(definition));
        };

    // An Array field/index projection of a real place is itself a
    // place: the array is inline storage inside the owner, so its
    // identity carries the element address (like a ref-typed
    // projection) and index stores/replace/span/scan through it
    // reach the owner instead of a detached copy. A by-value
    // parameter is not a place even when passed Indirect (that
    // address is the caller's slot), and neither is a value copy.
    const auto array_projection_is_place =
        [&](const LirValue& object, std::string_view result_type) {
            const auto result = resolve_direct_type(
                program, strip_direct_ref(normalize_direct_type(result_type)));
            if (!result.has_value() || result->kind != DirectTypeKind::Array) {
                return false;
            }
            const std::string identity =
                binding_identity(object.bindingKey, object.text);
            std::optional<Definition> definition;
            if (const auto found = context.definitions.find(identity);
                found != context.definitions.end()) {
                definition = found->second;
            } else {
                for (const auto& [name, candidate] : pending_bindings) {
                    if (name == identity) {
                        definition = candidate;
                        break;
                    }
                }
            }
            if (!definition.has_value()) {
                return false;
            }
            if (definition->kind == Definition::Kind::Object) {
                return true;
            }
            if (definition->kind == Definition::Kind::Param) {
                return definition->is_address &&
                    is_direct_ref_type(definition->normalized_type);
            }
            return definition->is_address;
        };

    // Definitions first so duplicate identities fail before value checks;
    // defined_so_far still enforces emitter order during the scan below.
    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        context.block_label = function.blocks[i].label;
        context.block_index = i;
        for (std::size_t j = 0; j < function.blocks[i].insts.size(); ++j) {
            context.inst_index = j;
            const LirInst& inst = function.blocks[i].insts[j];
            context.set_inst_span(inst);
            if (const auto* object = std::get_if<LirObjectInst>(&inst)) {
                register_definition(
                    context, binding_identity(object->bindingKey, object->name),
                    Definition{Definition::Kind::Object, normalize_direct_type(object->type), i, j},
                    "object '" + object->name + "'");
            } else if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                register_definition(
                    context, unary->result,
                    Definition{Definition::Kind::Ssa, normalize_direct_type(unary->type), i, j},
                    "unary result '" + unary->result + "'");
            } else if (const auto* binary = std::get_if<LirBinaryInst>(&inst)) {
                register_definition(
                    context, binary->result,
                    Definition{Definition::Kind::Ssa, normalize_direct_type(binary->type), i, j},
                    "binary result '" + binary->result + "'");
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                if (call->result.has_value()) {
                    bool result_is_address = false;
                    if (call->kind == LirCallKind::Direct ||
                        call->kind == LirCallKind::ModuleDirect) {
                        const LirFunction* callee =
                            resolve_direct_callee(program, call->callee, call->calleeSymbol);
                        // An Indirect result identity holds its
                        // result-slot address; a `ref Array[T, N]`
                        // result identity holds the owner's
                        // address itself (pointer return ABI), so
                        // index/scan/span/field access on the call
                        // result reaches the owner, not a copy.
                        result_is_address = callee != nullptr &&
                            (callee->returnPassKind == AbiPassKind::Indirect ||
                             direct_ref_inline_is_address(
                                 program, callee->returnType));
                    } else if (call->kind == LirCallKind::Builtin) {
                        const std::string builtin_tag =
                            call->builtinTag.value_or(tail_segment(call->callee));
                        result_is_address = builtin_tag == "Anchor.get" ||
                            builtin_tag == "Arena.get" ||
                            builtin_tag == "Arena.get_mut" ||
                            builtin_tag == "Pool.get" ||
                            builtin_tag == "Pool.get_mut" ||
                            builtin_tag == "Pool.take";
                        if (builtin_tag == "Default.default") {
                            // Container and `@derive(Default)` shape
                            // Default is constructed into a stack
                            // slot (the choice-construction pattern),
                            // so the result identity holds its
                            // address; scalar/text/Unit Default is
                            // an SSA value.
                            const auto resolved = resolve_direct_type(
                                program,
                                strip_direct_ref(
                                    normalize_direct_type(call->type)));
                            result_is_address = resolved.has_value() &&
                                (resolved->kind == DirectTypeKind::Vec ||
                                 resolved->kind == DirectTypeKind::Set ||
                                 resolved->kind == DirectTypeKind::Map ||
                                 resolved->kind == DirectTypeKind::Queue ||
                                 resolved->kind == DirectTypeKind::Array ||
                                 resolved->kind == DirectTypeKind::Choice ||
                                 resolved->kind == DirectTypeKind::Shape ||
                                 resolved->kind == DirectTypeKind::Tuple);
                        }
                    }
                    register_definition(
                        context, *call->result,
                        Definition{
                            Definition::Kind::Ssa, normalize_direct_type(call->type), i, j,
                            result_is_address},
                        "call result '" + *call->result + "'");
                }
            } else if (const auto* field = std::get_if<LirFieldInst>(&inst)) {
                // A ref-typed field result is a borrowed projection
                // (value.inner through a ref Outer): its identity
                // carries the field's real address inside the owner,
                // so a further nested read (value.inner.left) has a
                // supported address instead of a detached copy. An
                // Array field of a real place is a place the same
                // way (box.values[0] = ... reaches the owner).
                register_definition(
                    context, field->result,
                    Definition{
                        Definition::Kind::Ssa, normalize_direct_type(field->type), i, j,
                        field->address ||
                            is_direct_ref_type(normalize_direct_type(field->type)) ||
                            array_projection_is_place(field->object, field->type)},
                    "field result '" + field->result + "'");
            } else if (const auto* make = std::get_if<LirChoiceMakeInst>(&inst)) {
                register_definition(
                    context, make->result,
                    Definition{
                        Definition::Kind::Ssa, normalize_direct_type(make->type), i, j, true},
                    "choice construction result '" + make->result + "'");
            } else if (const auto* view = std::get_if<LirStrRangeViewInst>(&inst)) {
                register_definition(
                    context, view->result,
                    Definition{
                        Definition::Kind::Ssa, normalize_direct_type(view->type), i, j,
                        view->safeResult},
                    "Str range view result '" + view->result + "'");
            } else if (const auto* index = std::get_if<LirIndexInst>(&inst)) {
                // A nested Array element of a real place is a place
                // too (nested[0][1] = ... reaches the owner).
                register_definition(
                    context, index->result,
                    Definition{
                        Definition::Kind::Ssa, normalize_direct_type(index->type), i, j,
                        index->address ||
                            array_projection_is_place(index->object, index->type)},
                    "index result '" + index->result + "'");
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                // Scan bindings materialize at the body block start, which
                // must be reached only from the header (checked again with
                // the scan_init pairing during the main scan).
                const auto target = block_indices.find(iter->bodyLabel);
                if (target != block_indices.end()) {
                    if (function.blocks[target->second].predecessors.size() != 1 ||
                        function.blocks[target->second].predecessors.front() !=
                            function.blocks[i].label) {
                        reject_admission(
                            "function '" + function.name + "' scan body block '" +
                            iter->bodyLabel + "' is not reached only from its header block.");
                    }
                    add_binding_definition(
                        binding_identity(iter->itemBindingKey, iter->itemName),
                        Definition{
                            Definition::Kind::Binding, normalize_direct_type(iter->itemType),
                            target->second, 0,
                            // A `ref T` scan item holds the element
                            // address inside the owner, like a ref
                            // payload binding.
                            is_direct_ref_type(normalize_direct_type(iter->itemType))});
                    if (!iter->indexName.empty()) {
                        add_binding_definition(
                            binding_identity(iter->indexBindingKey, iter->indexName),
                            Definition{
                                Definition::Kind::Binding, "USize", target->second, 0});
                    }
                }
            } else if (const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                const auto choice = resolve_direct_type(
                    program, strip_direct_ref(normalize_direct_type(switch_inst->value.type)));
                if (choice.has_value() && choice->kind == DirectTypeKind::Choice) {
                    for (const LirSwitchCase& item : switch_inst->cases) {
                        if (item.tag == "_") {
                            continue;
                        }
                        const auto target = block_indices.find(item.targetLabel);
                        const DirectCaseInfo* case_info = nullptr;
                        for (const DirectCaseInfo& candidate : choice->cases) {
                            if (candidate.name == item.tag) {
                                case_info = &candidate;
                                break;
                            }
                        }
                        if (target == block_indices.end() || case_info == nullptr ||
                            item.bindings.size() != case_info->payload_types.size()) {
                            continue;
                        }
                        // Payload bindings materialize at the target block
                        // start, which must be reached only from here.
                        if (function.blocks[target->second].predecessors.size() != 1 ||
                            function.blocks[target->second].predecessors.front() !=
                                function.blocks[i].label) {
                            reject_admission(
                                "function '" + function.name + "' switch case '" + item.tag +
                                "' binding block '" + item.targetLabel +
                                "' is not reached only from the switch block.");
                        }
                        for (std::size_t k = 0; k < item.bindings.size(); ++k) {
                            const std::string identity = binding_identity(
                                k < item.bindingKeys.size() ? item.bindingKeys[k] : "",
                                item.bindings[k]);
                            // A borrowed payload binding is a
                            // `ref payload` view of the owner's
                            // slot: definition type carries the
                            // borrow and the identity holds the
                            // slot address, like a ref scan item.
                            const bool borrowed =
                                k < item.bindingBorrowed.size() &&
                                item.bindingBorrowed[k];
                            const std::string definition_type =
                                borrowed &&
                                        !is_direct_ref_type(
                                            normalize_direct_type(
                                                case_info->payload_types[k]))
                                    ? "ref " + case_info->payload_types[k]
                                    : case_info->payload_types[k];
                            add_binding_definition(
                                identity,
                                Definition{
                                    Definition::Kind::Binding, definition_type,
                                    target->second, 0,
                                    borrowed ||
                                        binding_is_address(program, case_info->payload_types[k])});
                        }
                    }
                }
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
                const auto choice = resolve_direct_type(
                    program, strip_direct_ref(normalize_direct_type(try_inst->value.type)));
                if (choice.has_value() && choice->kind == DirectTypeKind::Choice) {
                    const DirectCaseInfo* ok = nullptr;
                    const DirectCaseInfo* fail = nullptr;
                    for (const DirectCaseInfo& candidate : choice->cases) {
                        if (candidate.name == "Ok") ok = &candidate;
                        if (candidate.name == "Fail") fail = &candidate;
                    }
                    if (ok != nullptr && ok->payload_types.size() == 1) {
                        if (try_inst->successLabel.empty()) {
                            add_binding_definition(
                                binding_identity(try_inst->okBindingKey, try_inst->okName),
                                Definition{
                                    Definition::Kind::Binding, ok->payload_types.front(), i, j,
                                    binding_is_address(program, ok->payload_types.front()), true});
                        } else if (const auto target = block_indices.find(try_inst->successLabel);
                                   target != block_indices.end()) {
                            if (function.blocks[target->second].predecessors.size() != 1 ||
                                function.blocks[target->second].predecessors.front() !=
                                    function.blocks[i].label) {
                                reject_admission(
                                    "function '" + function.name + "' try success block '" +
                                    try_inst->successLabel +
                                    "' is not reached only from the try block.");
                            }
                            add_binding_definition(
                                binding_identity(try_inst->okBindingKey, try_inst->okName),
                                Definition{
                                    Definition::Kind::Binding, ok->payload_types.front(),
                                    target->second, 0,
                                    binding_is_address(program, ok->payload_types.front())});
                        }
                    }
                    if (fail != nullptr && fail->payload_types.size() == 1) {
                        if (const auto target = block_indices.find(try_inst->failLabel);
                            target != block_indices.end()) {
                            if (function.blocks[target->second].predecessors.size() != 1 ||
                                function.blocks[target->second].predecessors.front() !=
                                    function.blocks[i].label) {
                                reject_admission(
                                    "function '" + function.name + "' try fail block '" +
                                    try_inst->failLabel +
                                    "' is not reached only from the try block.");
                            }
                            add_binding_definition(
                                binding_identity(try_inst->failBindingKey, try_inst->failName),
                                Definition{
                                    Definition::Kind::Binding, fail->payload_types.front(),
                                    target->second, 0,
                                    binding_is_address(
                                        program, fail->payload_types.front())});
                        }
                    }
                }
            } else if (const auto* phi = std::get_if<LirPhiInst>(&inst)) {
                register_definition(
                    context, phi->result,
                    Definition{Definition::Kind::PhiControl, "Control", i, j},
                    "phi result '" + phi->result + "'");
            }
        }
    }

    for (auto& [identity, definition] : pending_bindings) {
        if (context.definitions.contains(identity)) {
            reject_admission("function '" + function.name +
                "' binding identity '" + identity +
                "' collides with an existing definition.");
        }
        context.binding_definitions.emplace_back(identity, std::move(definition));
    }

    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        const LirBlock& block = function.blocks[i];
        context.block_label = block.label;
        context.block_index = i;
        for (std::size_t j = 0; j < block.insts.size(); ++j) {
            context.inst_index = j;
            const LirInst& inst = block.insts[j];
            context.set_inst_span(inst);
            if (const auto* object = std::get_if<LirObjectInst>(&inst)) {
                const DirectTypeInfo object_info =
                    require_admitted_type(context, object->type, "object");
                if (object_info.kind == DirectTypeKind::Ref) {
                    // Borrowed objects store the owner's address in a
                    // ptr slot in both backends (maturity K14), with no
                    // drop for the borrow, so mutation through a local
                    // `ref mut` binding reaches the owner. A local ref
                    // Array object holds the array address the same way
                    // (the Arena.alloc result proves it), as do a
                    // ref Array parameter and a returned ref Array
                    // bound to a local.
                    const auto inner = resolve_direct_type(program, object_info.element_type);
                    if (!inner.has_value() ||
                        inner->kind == DirectTypeKind::Ref) {
                        reject_admission(context.where() + ": object '" + object->name +
                            "' borrowed type '" + object->type +
                            "' is not supported by the native backend yet.");
                    }
                }
                if (object->storage != "stack") {
                    reject_admission(context.where() + ": object '" + object->name +
                        "' storage '" + object->storage + "' is not supported by the native backend yet.");
                }
                context.defined_so_far.insert(binding_identity(object->bindingKey, object->name));
            } else if (const auto* phi = std::get_if<LirPhiInst>(&inst)) {
                if (phi->type != "Control") {
                    reject_admission(context.where() + ": phi '" + phi->result + "' type '" +
                        phi->type + "' is not supported by the native backend yet (only control-flow merges are).");
                }
                std::set<std::string> input_labels;
                for (const LirPhiInput& input : phi->inputs) {
                    if (!input_labels.insert(input.label).second) {
                        reject_admission(context.where() + ": phi '" + phi->result +
                            "' repeats predecessor '" + input.label + "'.");
                    }
                    if (!starts_with(input.value.text, "ctrl.")) {
                        reject_admission(context.where() + ": phi '" + phi->result +
                            "' input from '" + input.label + "' is not a control value.");
                    }
                }
                const std::set<std::string> declared(
                    block.predecessors.begin(), block.predecessors.end());
                if (input_labels != declared) {
                    reject_admission(context.where() + ": phi '" + phi->result +
                        "' inputs do not match the block predecessor set.");
                }
                context.defined_so_far.insert(phi->result);
            } else if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                const std::string identity =
                    binding_identity(store->targetBindingKey, store->target);
                const auto found_it = context.definitions.find(identity);
                const auto binding_found = lookup_definition(context, identity);
                if (store->throughBorrow) {
                    const auto& found = binding_found;
                    // Write-through assignment: target is a ref mut
                    // view (local borrow object or address parameter)
                    // and the value is the inner type. A shared ref
                    // or a by-value parameter has no real store target.
                    if (!found.has_value() ||
                        (found->kind != Definition::Kind::Object &&
                         !(found->kind == Definition::Kind::Param &&
                           found->is_address) &&
                         !(found->kind == Definition::Kind::Binding &&
                           found->is_address))) {
                        reject_admission(context.where() +
                            ": store-through target '" + store->target +
                            "' does not resolve to a borrow object or "
                            "address parameter.");
                    }
                    if (!starts_with(found->normalized_type, "ref mut ")) {
                        reject_admission(context.where() +
                            ": store-through target '" + store->target +
                            "' has type '" + found->normalized_type +
                            "', not a ref mut view.");
                    }
                    validate_value(
                        context, store->value,
                        strip_direct_ref(found->normalized_type), "store");
                } else {
                    if (found_it == context.definitions.end() ||
                        !context.defined_so_far.contains(identity) ||
                        found_it->second.kind != Definition::Kind::Object) {
                        reject_admission(context.where() + ": store target '" + store->target +
                            "' does not resolve to a supported stack object.");
                    }
                    validate_value(context, store->value, found_it->second.normalized_type, "store");
                }
            } else if (const auto* return_inst = std::get_if<LirReturnInst>(&inst)) {
                validate_value(context, return_inst->value, return_type, "return");
                // Returning a `fn(A) -> R` binding, parameter, or
                // popped/replaced element moves the owned fat
                // pointer to the caller. No extra check is needed
                // here: a borrow-capture closure can never reach a
                // return, because validate_borrow_escape (at its
                // creation, in whichever function created it)
                // rejects every derived escape use -- return,
                // store, capture, and forwarding to a parameter
                // the fixpoint proves escaping, which includes a
                // parameter that is itself returned or stored.
            } else if (const auto* discard = std::get_if<LirDiscardInst>(&inst)) {
                validate_value(context, discard->value, "", "discard");
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                require_admitted_type(context, drop->type, "drop");
                const std::string identity = binding_identity(drop->bindingKey, drop->name);
                const auto definition = lookup_definition(context, identity);
                if (!definition.has_value() ||
                    definition->kind == Definition::Kind::PhiControl) {
                    reject_admission(context.where() + ": drop '" + drop->name +
                        "' does not resolve to a supported definition.");
                }
                if (!direct_types_compatible(drop->type, definition->normalized_type)) {
                    reject_admission(context.where() + ": drop '" + drop->name + "' type '" +
                        drop->type + "' does not match its definition type '" +
                        definition->normalized_type + "'.");
                }
                if (is_direct_ref_type(normalize_direct_type(drop->type)) ||
                    is_direct_ref_type(definition->normalized_type)) {
                    // Dropping a borrow frees the owner's memory --
                    // except the pointee drop of an assignment
                    // through a `ref mut` view (a mutated closure
                    // capture's environment slot): the old pointee
                    // drops, then a store-through in the same block
                    // reinitializes the slot, so the owner storage
                    // is never left holding a dropped value.
                    bool reinitialized = false;
                    if (starts_with(definition->normalized_type, "ref mut ") &&
                        normalize_direct_type(drop->type) ==
                            strip_direct_ref(definition->normalized_type)) {
                        for (std::size_t k = j + 1;
                             k < block.insts.size() && !reinitialized; ++k) {
                            const auto* store =
                                std::get_if<LirStoreInst>(&block.insts[k]);
                            reinitialized = store != nullptr &&
                                store->throughBorrow &&
                                binding_identity(
                                    store->targetBindingKey, store->target) ==
                                    identity;
                        }
                    }
                    if (!reinitialized) {
                        reject_admission(context.where() + ": drop '" +
                            drop->name + "' of borrowed type '" + drop->type +
                            "' is not supported by the native backend yet.");
                    }
                }
            } else if (const auto* flag = std::get_if<LirDropFlagInst>(&inst)) {
                const std::string identity =
                    binding_identity(flag->bindingKey, flag->name);
                const auto definition = lookup_definition(context, identity);
                if (!definition.has_value() ||
                    definition->kind == Definition::Kind::PhiControl) {
                    reject_admission(context.where() + ": drop flag '" + flag->name +
                        "' does not resolve to a supported definition.");
                }
            } else if (const auto* branch = std::get_if<LirBranchInst>(&inst)) {
                const std::string effective = strip_direct_ref(
                    validate_value(context, branch->condition, "", "branch condition"));
                if (effective != "Bool" && !is_direct_integer_type(effective)) {
                    reject_admission(context.where() + ": branch condition type '" + effective +
                        "' is not supported by the native backend yet.");
                }
            } else if (std::holds_alternative<LirGotoInst>(inst) ||
                       std::holds_alternative<LirBreakInst>(inst) ||
                       std::holds_alternative<LirContinueInst>(inst) ||
                       std::holds_alternative<LirDefectInst>(inst)) {
                // Targets already checked with the control edges.
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                validate_call(context, *call);
                if (call->result.has_value()) {
                    context.defined_so_far.insert(*call->result);
                }
            } else if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                require_admitted_type(context, unary->type, "unary result");
                const std::string result_type =
                    strip_direct_ref(normalize_direct_type(unary->type));
                if (unary->op == "-") {
                    if (!is_direct_integer_type(result_type) &&
                        !is_direct_floating_type(result_type)) {
                        reject_admission(context.where() + ": unary '-' result type '" +
                            unary->type + "' is not numeric.");
                    }
                    // A negated minimum literal (128_Int8 under unary '-')
                    // only fits after negation; validate the negated form.
                    LirValue operand = unary->operand;
                    if (const auto literal = parse_integer_literal_value(operand.text);
                        literal.has_value() && !literal->negative &&
                        (is_signed_direct_integer_type(result_type) ||
                         result_type == "Char")) {
                        operand.text = "-" + operand.text;
                    }
                    validate_value(context, operand, result_type, "unary operand");
                } else if (unary->op.rfind("as:", 0) == 0) {
                    // A context-free literal operand takes its default type
                    // (integer -> Int32, float -> Float64), matching the
                    // legacy backend; it is not an unsupported type.
                    const std::string operand_type =
                        unary->operand.type == "integer literal" ? "Int32"
                        : unary->operand.type == "float literal" ? "Float64"
                        : unary->operand.type;
                    const DirectTypeInfo operand_info =
                        require_admitted_type(context, operand_type, "cast operand");
                    if (operand_info.kind == DirectTypeKind::Fn ||
                        require_admitted_type(context, unary->type, "cast result")
                                .kind == DirectTypeKind::Fn) {
                        reject_admission(context.where() +
                            ": casting a closure value is not supported by "
                            "the native backend yet. Hint: keep the "
                            "`fn(A) -> R` type, or use a named `fn` today.");
                    }
                    // Literal operands wrap into their default type before
                    // the cast, exactly as on the legacy path, so the
                    // range check in validate_value does not apply.
                    if (unary->operand.type != "integer literal" &&
                        unary->operand.type != "float literal") {
                        validate_value(context, unary->operand,
                            strip_direct_ref(normalize_direct_type(operand_type)), "cast operand");
                    }
                } else if (unary->op == "~") {
                    if (!is_direct_integer_type(result_type)) {
                        reject_admission(context.where() + ": unary '~' result type '" +
                            unary->type + "' is not an integer type.");
                    }
                    validate_value(context, unary->operand, result_type, "unary operand");
                } else if (unary->op == "not") {
                    if (result_type != "Bool") {
                        reject_admission(context.where() + ": unary 'not' result type '" +
                            unary->type + "' is not Bool.");
                    }
                    validate_value(context, unary->operand, "Bool", "unary operand");
                } else {
                    reject_admission(context.where() + ": unary op '" + unary->op +
                        "' is not supported by the native backend yet.");
                }
                context.defined_so_far.insert(unary->result);
            } else if (const auto* binary = std::get_if<LirBinaryInst>(&inst)) {
                validate_binary(context, *binary);
                context.defined_so_far.insert(binary->result);
            } else if (const auto* field = std::get_if<LirFieldInst>(&inst)) {
                validate_field(context, *field);
                context.defined_so_far.insert(field->result);
            } else if (const auto* store_field = std::get_if<LirStoreFieldInst>(&inst)) {
                validate_store_field(context, *store_field);
            } else if (const auto* make = std::get_if<LirChoiceMakeInst>(&inst)) {
                validate_choice_make(context, *make);
                context.defined_so_far.insert(make->result);
            } else if (const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                validate_switch(context, *switch_inst);
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
                validate_try(context, *try_inst);
            } else if (const auto* view = std::get_if<LirStrRangeViewInst>(&inst)) {
                validate_str_range_view(context, *view);
                context.defined_so_far.insert(view->result);
            } else if (const auto* init = std::get_if<LirScanInitInst>(&inst)) {
                validate_scan_init(context, *init);
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                validate_iter_next(context, *iter);
            } else if (const auto* index = std::get_if<LirIndexInst>(&inst)) {
                validate_index(context, *index);
                context.defined_so_far.insert(index->result);
            } else if (const auto* store_index = std::get_if<LirStoreIndexInst>(&inst)) {
                validate_store_index(context, *store_index);
            } else if (const auto* bounds = std::get_if<LirBoundsCheckInst>(&inst)) {
                validate_bounds_check(context, *bounds);
            } else {
                reject_admission(context.where() + ": " + inst_kind_name(inst) +
                    " instruction is not supported by the native backend yet.");
            }
        }
    }
    for (const auto& [state_key, state] : context.scan_states) {
        if (!state.has_next) {
            reject_admission("function '" + function.name + "' scan init '" + state_key +
                "' has no matching iterator next.");
        }
    }
    validate_ownership_flow(context);
}

} // namespace admission_detail

} // namespace claw::codegen::direct
