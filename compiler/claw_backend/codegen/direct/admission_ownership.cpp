#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <unordered_map>
#include <utility>
#include <vector>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {
namespace {

// CFG initialization/ownership-state verification. Admission must not
// trust the frontend to have scheduled drops correctly: double drop,
// use-after-drop, use of an uninitialized object, and moving an owned
// value into storage then dropping the source all generate double
// frees in the builder, so they reject here.
//
// State per identity, joined at block entries (must-analysis):
//   Unknown  no predecessor information yet (top)
//   Uninit   object allocated, no store yet on every path
//   Live     initialized and owned on every path
//   Dropped  dropped/moved on every path
//   Maybe    paths disagree (bottom; any use/drop rejects)
enum class OwnState { Unknown, Uninit, Live, Dropped, Maybe };

// Copyable-closure provenance, joined alongside ownership: a
// `fn(A) -> R` value proven to carry a borrow or
// non-capturing environment (created by `Closure.create`,
// never `Closure.create_move`, a parameter, or a container
// element) copies by duplicating the fat pointer -- its
// environment drop header is null, so both copies may call
// and drop without freeing anything. The frontend accepts
// exactly those copies (`var g = f` with `f` a borrow/static
// closure, both called afterwards) and rejects copying a
// `move`/parameter closure as use-after-move (CAT0201), so
// admission must not mark the source dropped for the proven
// copy, or a legal program rejects here as used-after-move.
// Provenance is a must-analysis: an identity is copyable at a
// join only when every reaching path proves it, and any
// rebind from an unproven source clears it.
struct StateMap {
    std::unordered_map<std::string, OwnState> own;
    std::unordered_map<std::string, bool> copyable_closure;
    bool operator==(const StateMap&) const = default;
};

OwnState join_state(OwnState left, OwnState right) {
    if (left == OwnState::Unknown) return right;
    if (right == OwnState::Unknown) return left;
    return left == right ? left : OwnState::Maybe;
}

bool join_into(StateMap& target, const StateMap& source) {
    bool changed = false;
    for (const auto& [identity, state] : source.own) {
        const auto found = target.own.find(identity);
        if (found == target.own.end()) {
            target.own.emplace(identity, state);
            changed = true;
        } else {
            const OwnState joined = join_state(found->second, state);
            if (joined != found->second) {
                found->second = joined;
                changed = true;
            }
        }
    }
    for (const auto& [identity, copyable] : source.copyable_closure) {
        const auto found = target.copyable_closure.find(identity);
        if (found == target.copyable_closure.end()) {
            target.copyable_closure.emplace(identity, copyable);
            changed = true;
        } else if (found->second && !copyable) {
            found->second = false;
            changed = true;
        }
    }
    return changed;
}

struct FlowChecker {
    FunctionContext& context;
    bool verify = false;

    bool tracked(const std::string& identity) const {
        if (context.definitions.contains(identity)) {
            return context.definitions.at(identity).kind !=
                Definition::Kind::PhiControl;
        }
        for (const auto& [candidate, definition] : context.binding_definitions) {
            if (candidate == identity) {
                return true;
            }
        }
        return false;
    }

    bool owned(const std::string& identity) const {
        std::string type;
        if (context.definitions.contains(identity)) {
            type = context.definitions.at(identity).normalized_type;
        } else {
            for (const auto& [candidate, definition] : context.binding_definitions) {
                if (candidate == identity) {
                    type = definition.normalized_type;
                    break;
                }
            }
        }
        if (type.empty() || is_direct_ref_type(type)) {
            return false;
        }
        const auto info = resolve_direct_type(context.program, type);
        return info.has_value() && info->owned_drop;
    }

    void require_live(StateMap& state, const std::string& identity,
                      const std::string& role) {
        if (!verify || !tracked(identity)) {
            return;
        }
        const auto found = state.own.find(identity);
        const OwnState current =
            found == state.own.end() ? OwnState::Unknown : found->second;
        if (current == OwnState::Live || current == OwnState::Unknown) {
            return;
        }
        const char* problem = current == OwnState::Uninit
            ? "is used before initialization"
            : current == OwnState::Dropped
                ? "is used after drop/move"
                : "may be uninitialized or already dropped on some path";
        reject_admission(context.where() + ": " + role + " value '" + identity +
            "' " + problem + " (ownership-state verification).");
    }

    void use_value(StateMap& state, const LirValue& value, const std::string& role) {
        require_live(state, binding_identity(value.bindingKey, value.text), role);
    }

    // Moving an owned identity into storage/choice payload transfers
    // ownership; the source is dead afterwards.
    void move_value(StateMap& state, const LirValue& value, const std::string& role) {
        const std::string identity = binding_identity(value.bindingKey, value.text);
        require_live(state, identity, role);
        // A borrowed store (value type ref T) copies the borrow; the
        // owner stays live and is dropped by its own cleanup.
        if (is_direct_ref_type(normalize_direct_type(value.type))) {
            return;
        }
        // A proven borrow/static closure copies: the source
        // stays live (see StateMap). Every other owned value,
        // including an unproven `fn` value, moves.
        const auto copyable = state.copyable_closure.find(identity);
        if (copyable != state.copyable_closure.end() && copyable->second &&
            normalize_direct_type(value.type).starts_with("fn(")) {
            return;
        }
        if (tracked(identity) && owned(identity)) {
            state.own[identity] = OwnState::Dropped;
        }
    }

    void define_live(
        StateMap& state, const std::string& identity,
        bool copyable_closure = false) {
        if (tracked(identity)) {
            state.own[identity] = OwnState::Live;
            state.copyable_closure[identity] = copyable_closure;
        }
    }

    bool copyable_source(StateMap& state, const LirValue& value) {
        if (!normalize_direct_type(value.type).starts_with("fn(")) {
            return false;
        }
        const auto found = state.copyable_closure.find(
            binding_identity(value.bindingKey, value.text));
        return found != state.copyable_closure.end() && found->second;
    }

    void transfer_block(std::size_t block_index, StateMap& state) {
        const LirBlock& block = context.function.blocks[block_index];
        context.block_label = block.label;
        context.block_index = block_index;
        // Payload/scan bindings materialize at their target block start.
        for (const auto& [identity, definition] : context.binding_definitions) {
            if (definition.block_index == block_index &&
                !definition.inline_try_binding) {
                state.own[identity] = OwnState::Live;
                state.copyable_closure[identity] = false;
            }
        }
        for (std::size_t j = 0; j < block.insts.size(); ++j) {
            context.inst_index = j;
            const LirInst& inst = block.insts[j];
            context.set_inst_span(inst);
            if (const auto* object = std::get_if<LirObjectInst>(&inst)) {
                // A zero-size object (an empty shape literal's
                // temporary) has no bytes and no field stores to
                // initialize it: its one value is present at
                // allocation, so it starts Live.
                const auto info = resolve_direct_type(
                    context.program,
                    strip_direct_ref(normalize_direct_type(object->type)));
                const std::string identity =
                    binding_identity(object->bindingKey, object->name);
                state.own[identity] =
                    info.has_value() && info->size_bytes == 0
                        ? OwnState::Live
                        : OwnState::Uninit;
                state.copyable_closure[identity] = false;
            } else if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                const bool copyable = copyable_source(state, store->value);
                move_value(state, store->value, "store");
                const std::string identity = binding_identity(
                    store->targetBindingKey, store->target);
                state.own[identity] = OwnState::Live;
                state.copyable_closure[identity] = copyable;
            } else if (const auto* store = std::get_if<LirStoreFieldInst>(&inst)) {
                // Field store may be partial initialization of the object.
                move_value(state, store->value, "field store");
                const std::string identity = binding_identity(
                    store->object.bindingKey, store->object.text);
                state.own[identity] = OwnState::Live;
                state.copyable_closure[identity] = false;
            } else if (const auto* store = std::get_if<LirStoreIndexInst>(&inst)) {
                use_value(state, store->object, "index store object");
                use_value(state, store->index, "index store index");
                move_value(state, store->value, "index store");
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                const std::string identity =
                    binding_identity(drop->bindingKey, drop->name);
                if (!drop->conditional) {
                    require_live(state, identity, "drop");
                }
                // A conditional drop is guarded by the hidden
                // drop flag: a value present on some paths drops,
                // an absent one does not, and afterwards the
                // binding is absent on every path.
                if (tracked(identity)) {
                    state.own[identity] = OwnState::Dropped;
                    state.copyable_closure[identity] = false;
                }
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                if (call->builtinReceiver.has_value()) {
                    use_value(state, *call->builtinReceiver, "builtin receiver");
                }
                for (const LirValue& arg : call->args) {
                    use_value(state, arg, "call argument");
                }
                if (call->result.has_value()) {
                    define_live(
                        state, *call->result,
                        call->builtinTag.has_value() &&
                            *call->builtinTag == "Closure.create");
                }
            } else if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                use_value(state, unary->operand, "unary operand");
                define_live(state, unary->result);
            } else if (const auto* binary = std::get_if<LirBinaryInst>(&inst)) {
                use_value(state, binary->left, "binary left operand");
                use_value(state, binary->right, "binary right operand");
                define_live(state, binary->result);
            } else if (const auto* field = std::get_if<LirFieldInst>(&inst)) {
                use_value(state, field->object, "field access object");
                define_live(state, field->result);
            } else if (const auto* index = std::get_if<LirIndexInst>(&inst)) {
                use_value(state, index->object, "index object");
                use_value(state, index->index, "index");
                define_live(state, index->result);
            } else if (const auto* make = std::get_if<LirChoiceMakeInst>(&inst)) {
                for (const LirValue& payload : make->payloads) {
                    move_value(state, payload, "choice payload");
                }
                define_live(state, make->result);
            } else if (const auto* view = std::get_if<LirStrRangeViewInst>(&inst)) {
                use_value(state, view->receiver, "Str range receiver");
                use_value(state, view->range, "Str range");
                define_live(state, view->result);
            } else if (const auto* ret = std::get_if<LirReturnInst>(&inst)) {
                use_value(state, ret->value, "return");
            } else if (const auto* discard = std::get_if<LirDiscardInst>(&inst)) {
                use_value(state, discard->value, "discard");
            } else if (const auto* branch = std::get_if<LirBranchInst>(&inst)) {
                use_value(state, branch->condition, "branch condition");
            } else if (const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                use_value(state, switch_inst->value, "switch value");
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
                use_value(state, try_inst->value, "try value");
                if (try_inst->successLabel.empty()) {
                    define_live(state, binding_identity(
                        try_inst->okBindingKey, try_inst->okName));
                }
            } else if (const auto* init = std::get_if<LirScanInitInst>(&inst)) {
                use_value(state, init->iterable, "scan iterable");
            } else if (const auto* bounds = std::get_if<LirBoundsCheckInst>(&inst)) {
                if (bounds->receiver.has_value()) {
                    use_value(state, *bounds->receiver, "bounds check receiver");
                }
                for (const LirValue& arg : bounds->args) {
                    use_value(state, arg, "bounds check argument");
                }
            }
            // Phi/goto/break/continue/defect/iter-next carry no values.
        }
    }
};

} // namespace

void validate_ownership_flow(FunctionContext& context) {
    const std::size_t block_count = context.function.blocks.size();
    std::vector<StateMap> in_states(block_count);
    std::vector<StateMap> out_states(block_count);

    // Definite assignment (ratified design decision, 2026-12-22) reaches admission
    // as CFG edges, so the join must follow the edges that can
    // actually run: a literal branch condition (`if true { x =
    // 1 }`) never takes its dead edge, and a scan over an Array
    // (always at least one element) or a provably non-empty
    // range literal reaches its exit only after a body
    // iteration, i.e. with the back-edge state, not the
    // zero-iteration header state. Reachability/dominators and
    // the builder keep every edge; only this join prunes.
    std::unordered_map<std::string, std::size_t> block_index;
    for (std::size_t i = 0; i < block_count; ++i) {
        block_index.emplace(context.function.blocks[i].label, i);
    }
    std::unordered_map<std::string, bool> literal_temps;
    for (const LirBlock& block : context.function.blocks) {
        for (const LirInst& inst : block.insts) {
            if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                if (unary->op == "not" &&
                    (unary->operand.text == "true" ||
                     unary->operand.text == "false")) {
                    literal_temps[unary->result] =
                        unary->operand.text == "false";
                }
            }
        }
    }
    const auto literal_condition =
        [&](const LirValue& condition) -> std::optional<bool> {
        if (condition.text == "true") return true;
        if (condition.text == "false") return false;
        const auto found = literal_temps.find(condition.text);
        if (found != literal_temps.end()) return found->second;
        return std::nullopt;
    };
    // For each scan-over-Array header block, the exit block whose
    // in-state comes from the header's back edges instead.
    std::unordered_map<std::size_t, std::size_t> scan_exit_of_header;
    std::unordered_map<std::size_t, std::size_t> scan_init_block_of_header;
    for (std::size_t i = 0; i < block_count; ++i) {
        for (const LirInst& inst : context.function.blocks[i].insts) {
            if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                std::string type = iter->iterable.type;
                if (type.starts_with("ref mut ")) type = type.substr(8);
                if (type.starts_with("ref ")) type = type.substr(5);
                if (iter->mustEnter || type.starts_with("Array[")) {
                    const auto exit_found = block_index.find(iter->exitLabel);
                    if (exit_found != block_index.end()) {
                        scan_exit_of_header[i] = exit_found->second;
                    }
                }
            }
        }
    }
    // The scan-init block is the header predecessor that is not
    // a back edge; every other predecessor completed an
    // iteration. Identify it as the predecessor holding the
    // matching scan_init (same item binding key as iter_next).
    for (const auto& [header, exit_block] : scan_exit_of_header) {
        (void)exit_block;
        std::string item_key;
        for (const LirInst& inst : context.function.blocks[header].insts) {
            if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                item_key = iter->itemBindingKey;
            }
        }
        for (std::size_t i = 0; i < block_count; ++i) {
            for (const LirInst& inst : context.function.blocks[i].insts) {
                if (const auto* init = std::get_if<LirScanInitInst>(&inst)) {
                    if (init->itemBindingKey == item_key &&
                        !item_key.empty()) {
                        scan_init_block_of_header[header] = i;
                    }
                }
            }
        }
    }
    const auto edge_is_live = [&](std::size_t from,
                                  std::size_t successor) -> bool {
        const LirBlock& block = context.function.blocks[from];
        if (!block.insts.empty()) {
            if (const auto* branch =
                    std::get_if<LirBranchInst>(&block.insts.back())) {
                if (const auto literal = literal_condition(branch->condition)) {
                    const std::string& taken =
                        *literal ? branch->trueLabel : branch->falseLabel;
                    const auto found = block_index.find(taken);
                    return found != block_index.end() &&
                        found->second == successor;
                }
            }
        }
        return true;
    };
    for (const auto& [identity, definition] : context.definitions) {
        if (definition.kind == Definition::Kind::Param) {
            in_states[0].own[identity] = OwnState::Live;
            in_states[0].copyable_closure[identity] = false;
        }
    }
    FlowChecker checker{context, false};
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t i = 0; i < block_count; ++i) {
            if (!context.reachable_blocks[i]) {
                continue;
            }
            StateMap state = in_states[i];
            checker.transfer_block(i, state);
            if (state != out_states[i]) {
                out_states[i] = state;
                changed = true;
            }
            for (const std::size_t successor : context.successor_edges[i]) {
                if (!edge_is_live(i, successor)) {
                    continue;
                }
                const auto scan_exit = scan_exit_of_header.find(i);
                if (scan_exit != scan_exit_of_header.end() &&
                    scan_exit->second == successor) {
                    // Exit after at least one iteration: join the
                    // back-edge out-states (every header
                    // predecessor except the scan-init block),
                    // never the zero-iteration header state.
                    const auto init_found =
                        scan_init_block_of_header.find(i);
                    for (std::size_t pred = 0; pred < block_count; ++pred) {
                        if (init_found != scan_init_block_of_header.end() &&
                            pred == init_found->second) {
                            continue;
                        }
                        const auto& edges = context.successor_edges[pred];
                        if (std::find(edges.begin(), edges.end(), i) ==
                            edges.end()) {
                            continue;
                        }
                        if (join_into(in_states[successor],
                                      out_states[pred])) {
                            changed = true;
                        }
                    }
                    continue;
                }
                if (join_into(in_states[successor], out_states[i])) {
                    changed = true;
                }
            }
        }
    }
    checker.verify = true;
    for (std::size_t i = 0; i < block_count; ++i) {
        if (!context.reachable_blocks[i]) {
            continue;
        }
        StateMap state = in_states[i];
        checker.transfer_block(i, state);
    }
}

} // namespace admission_detail

} // namespace claw::codegen::direct
