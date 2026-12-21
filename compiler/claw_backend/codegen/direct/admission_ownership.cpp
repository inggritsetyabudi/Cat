#include "claw_backend/codegen/direct/admission_internal.h"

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

using StateMap = std::unordered_map<std::string, OwnState>;

OwnState join_state(OwnState left, OwnState right) {
    if (left == OwnState::Unknown) return right;
    if (right == OwnState::Unknown) return left;
    return left == right ? left : OwnState::Maybe;
}

bool join_into(StateMap& target, const StateMap& source) {
    bool changed = false;
    for (const auto& [identity, state] : source) {
        const auto found = target.find(identity);
        if (found == target.end()) {
            target.emplace(identity, state);
            changed = true;
        } else {
            const OwnState joined = join_state(found->second, state);
            if (joined != found->second) {
                found->second = joined;
                changed = true;
            }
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
        const auto found = state.find(identity);
        const OwnState current =
            found == state.end() ? OwnState::Unknown : found->second;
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
        if (tracked(identity) && owned(identity)) {
            state[identity] = OwnState::Dropped;
        }
    }

    void define_live(StateMap& state, const std::string& identity) {
        if (tracked(identity)) {
            state[identity] = OwnState::Live;
        }
    }

    void transfer_block(std::size_t block_index, StateMap& state) {
        const LirBlock& block = context.function.blocks[block_index];
        context.block_label = block.label;
        context.block_index = block_index;
        // Payload/scan bindings materialize at their target block start.
        for (const auto& [identity, definition] : context.binding_definitions) {
            if (definition.block_index == block_index &&
                !definition.inline_try_binding) {
                state[identity] = OwnState::Live;
            }
        }
        for (std::size_t j = 0; j < block.insts.size(); ++j) {
            context.inst_index = j;
            const LirInst& inst = block.insts[j];
            context.set_inst_span(inst);
            if (const auto* object = std::get_if<LirObjectInst>(&inst)) {
                state[binding_identity(object->bindingKey, object->name)] =
                    OwnState::Uninit;
            } else if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                move_value(state, store->value, "store");
                state[binding_identity(store->targetBindingKey, store->target)] =
                    OwnState::Live;
            } else if (const auto* store = std::get_if<LirStoreFieldInst>(&inst)) {
                // Field store may be partial initialization of the object.
                move_value(state, store->value, "field store");
                state[binding_identity(store->object.bindingKey, store->object.text)] =
                    OwnState::Live;
            } else if (const auto* store = std::get_if<LirStoreIndexInst>(&inst)) {
                use_value(state, store->object, "index store object");
                use_value(state, store->index, "index store index");
                move_value(state, store->value, "index store");
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                const std::string identity =
                    binding_identity(drop->bindingKey, drop->name);
                require_live(state, identity, "drop");
                if (tracked(identity)) {
                    state[identity] = OwnState::Dropped;
                }
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                if (call->builtinReceiver.has_value()) {
                    use_value(state, *call->builtinReceiver, "builtin receiver");
                }
                for (const LirValue& arg : call->args) {
                    use_value(state, arg, "call argument");
                }
                if (call->result.has_value()) {
                    define_live(state, *call->result);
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
    for (const auto& [identity, definition] : context.definitions) {
        if (definition.kind == Definition::Kind::Param) {
            in_states[0][identity] = OwnState::Live;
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
