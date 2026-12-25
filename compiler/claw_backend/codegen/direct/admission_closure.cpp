#include "claw_backend/codegen/direct/admission_internal.h"

#include "claw_frontend/diagnostics/diagnostics.h"

#include <map>
#include <optional>
#include <unordered_map>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

namespace {

// A borrow capture copies the captured bits into a stack
// environment with a null drop header: dropping the closure
// drops nothing, and the owner drops exactly once at its own
// scope end. The copy is a read-only view of the owner's bits,
// so it is safe only while the owner is alive and unmutated
// (the frontend lexical borrow token proves the owner is not
// mutated or moved in the enclosing scope) and only if the
// closure value itself cannot escape its owner. The `fn(A) -> R`
// type does not distinguish borrow from move captures, so
// admission proves non-escape directly (validate_borrow_escape
// below): the closure may be called locally or passed to a
// parameter that itself only calls or forwards it, never
// stored, returned, captured, or called after an owner drops.
// A plain value (scalar, Id, Range, or an aggregate of plain
// values) additionally owns nothing and points at nothing.
// A `move` capture owns its environment slot on the heap and the
// environment drop drops the capture exactly once, so any
// natively resolved owned/aggregate type may be captured by
// `move` -- except borrowed storage anywhere inside it (Str,
// Span, a `ref` field): the frontend already rejects a `move`
// capture of a view binding, and this keeps a view nested in an
// aggregate from dangling inside an escaping environment. A
// nested `fn` value is owned (its own environment drops with
// this one), so it is admitted. A borrow capture of a
// top-level `Span` is admitted for the same reason a borrow
// capture of an owned value is: the fat pointer bits are
// copied read-only, the frontend guard keeps the owner
// unmutated, and non-escape is proven below.
bool contains_borrowed_storage(
    const DirectProgram& program, const std::string& type,
    std::unordered_set<std::string>& visiting) {
    const auto info = resolve_direct_type(program, type);
    if (!info.has_value()) {
        return true;
    }
    switch (info->kind) {
    case DirectTypeKind::Str:
    case DirectTypeKind::Span:
    case DirectTypeKind::Ref:
        return true;
    case DirectTypeKind::Array:
    case DirectTypeKind::Vec:
    case DirectTypeKind::Set:
    case DirectTypeKind::Map:
    case DirectTypeKind::Queue:
    case DirectTypeKind::Anchor:
    case DirectTypeKind::Arena:
    case DirectTypeKind::Pool:
        return contains_borrowed_storage(program, info->element_type, visiting);
    case DirectTypeKind::Tuple:
    case DirectTypeKind::Shape: {
        if (!visiting.insert(info->normalized).second) {
            return false; // cycle through an owned indirection
        }
        for (const DirectFieldInfo& field : info->fields) {
            if (contains_borrowed_storage(program, field.type, visiting)) {
                return true;
            }
        }
        return false;
    }
    case DirectTypeKind::Choice: {
        if (!visiting.insert(info->normalized).second) {
            return false;
        }
        for (const DirectCaseInfo& item : info->cases) {
            for (const std::string& payload : item.payload_types) {
                if (contains_borrowed_storage(program, payload, visiting)) {
                    return true;
                }
            }
        }
        return false;
    }
    default:
        return false;
    }
}

[[noreturn]] void reject_staged_capture(
    const FunctionContext& context, const std::string& tag,
    const std::string& capture_type, bool is_move) {
    reject_admission(context.where() + ": builtin '" + tag +
        "' capture type '" + capture_type +
        "' is not supported by the native backend yet: closure "
        "lowering admits plain and owned/aggregate borrow "
        "captures that stay local and owned/aggregate `move` "
        "captures in this slice; " +
        (is_move
             ? "a `move` capture of borrowed storage (Str, Span, or "
               "a view field) and zero-size captures are staged. "
               "Hint: capture the owning value by `move`, or use a "
               "named `fn` with explicit parameters today."
             : "a borrow capture of borrowed storage (Str, a "
               "`ref`/`ref mut` carrier, or a view field) and "
               "zero-size captures are staged. Hint: capture the "
               "owning value by borrow or by `move |...| ...` "
               "today."));
}

// Backstop for the frontend capture rules, at the one place the
// outlined body and the environment spelling meet: a capture
// that arrives by value (not `ref mut` into its environment
// slot) must not be mutated or moved out of inside the body.
// The frontend marks assignment, field/index assignment,
// `ref mut` lending, and `ref mut self` method calls as capture
// mutations and rejects moving an owned capture out; if any of
// those ever reach admission unmarked, the per-call copy would
// lose the mutation, alias the environment storage, or drop
// twice, so admission rejects by name instead of lowering it.
void validate_capture_use(
    FunctionContext& context, const LirFunction& outlined,
    std::size_t capture_index, const std::string& capture_type,
    bool owned_drop) {
    const LirParam& param = outlined.params[capture_index];
    const std::string identity =
        binding_identity(param.bindingKey, param.name);
    const auto is_capture = [&](const LirValue& value) {
        return binding_identity(value.bindingKey, value.text) == identity;
    };
    const auto reject = [&](const std::string& what) {
        reject_admission(context.where() + ": closure capture '" +
            param.name + "' of type '" + capture_type + "' is " + what +
            " inside the closure body, which is not supported by "
            "the native backend yet: a capture that is not spelled "
            "`ref mut` arrives as a per-call copy, so mutating or "
            "moving it would lose the write or drop the value "
            "twice. Hint: declare the captured binding with `var` "
            "and capture it by `move` so the mutation lands in the "
            "closure environment, or clone the capture inside the "
            "closure today.");
    };
    for (const LirBlock& block : outlined.blocks) {
        for (const LirInst& inst : block.insts) {
            if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                if (binding_identity(
                        store->targetBindingKey, store->target) == identity) {
                    reject("assigned to");
                }
                if (owned_drop && is_capture(store->value)) {
                    reject("moved into another binding");
                }
            } else if (
                const auto* field = std::get_if<LirStoreFieldInst>(&inst)) {
                if (is_capture(field->object)) {
                    reject("mutated through a field assignment");
                }
                if (owned_drop && is_capture(field->value)) {
                    reject("moved into a field");
                }
            } else if (
                const auto* index = std::get_if<LirStoreIndexInst>(&inst)) {
                if (is_capture(index->object)) {
                    reject("mutated through an index assignment");
                }
                if (owned_drop && is_capture(index->value)) {
                    reject("moved into an element");
                }
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                if (binding_identity(drop->bindingKey, drop->name) ==
                    identity) {
                    reject("dropped");
                }
            } else if (
                const auto* choice = std::get_if<LirChoiceMakeInst>(&inst)) {
                if (owned_drop) {
                    for (const LirValue& payload : choice->payloads) {
                        if (is_capture(payload)) {
                            reject("moved into a choice payload");
                        }
                    }
                }
            } else if (
                const auto* ret = std::get_if<LirReturnInst>(&inst)) {
                if (owned_drop && is_capture(ret->value)) {
                    reject("returned");
                }
            } else if (
                const auto* discard = std::get_if<LirDiscardInst>(&inst)) {
                if (owned_drop && is_capture(discard->value)) {
                    reject("discarded");
                }
            } else if (
                const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                // An owned pick consumes the per-call copy and
                // would drop payloads the environment still
                // holds. A borrowed pick (`ref` scrutinee) only
                // reads the copy: payload bindings are `ref
                // payload` views of the slot, nothing moves or
                // drops, so it lowers exactly.
                if (owned_drop && is_capture(switch_inst->value) &&
                    !is_direct_ref_type(normalize_direct_type(
                        switch_inst->value.type))) {
                    reject("picked apart");
                }
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                const std::string tag = call->builtinTag.value_or("");
                if (call->builtinReceiver.has_value() &&
                    is_capture(*call->builtinReceiver) &&
                    (starts_with(
                         normalize_direct_type(call->builtinReceiver->type),
                         "ref mut ") ||
                     tag.find(".push") != std::string::npos ||
                     tag.find(".pop") != std::string::npos ||
                     tag.find(".alloc") != std::string::npos ||
                     tag.find(".reset") != std::string::npos ||
                     tag.find(".get_mut") != std::string::npos ||
                     tag.find(".replace") != std::string::npos ||
                     tag.find(".insert") != std::string::npos ||
                     tag.find(".remove") != std::string::npos ||
                     tag.find(".clear") != std::string::npos ||
                     tag.find(".take") != std::string::npos)) {
                    reject("mutated through a method call");
                }
                // print/println and f-string interpolation borrow
                // their argument; a nested borrow capture copies
                // plain bits (an owned nested borrow capture is
                // rejected at its own creation). Every other
                // by-value owned argument moves the capture out.
                const bool borrowing_call = call->callee == "print" ||
                    call->callee == "println" || tag == "FString.format" ||
                    tag == "Closure.create";
                // A method call spells its receiver as the first
                // argument with the owned type, even when `self`
                // is a borrow: `cat.describe()` on a captured
                // `Cat` arrives as `Cat.describe(cat)` against a
                // `ref Cat` parameter. That is a read-only lend
                // of the per-call copy, not a move out of the
                // environment; a `ref mut self` or owned `self`
                // parameter still moves/mutates the copy and
                // rejects below.
                const LirFunction* callee =
                    tag.empty()
                        ? resolve_direct_callee(
                              context.program, call->callee,
                              call->calleeSymbol)
                        : nullptr;
                for (std::size_t a = 0; a < call->args.size(); ++a) {
                    const LirValue& arg = call->args[a];
                    if (!is_capture(arg)) {
                        continue;
                    }
                    if (starts_with(
                            normalize_direct_type(arg.type), "ref mut ")) {
                        reject("lent out as `ref mut`");
                    }
                    const bool ref_receiver =
                        a == 0 && callee != nullptr &&
                        !callee->params.empty() &&
                        normalize_direct_type(callee->params[0].type) ==
                            "ref " + normalize_direct_type(capture_type);
                    if (owned_drop && !borrowing_call && !ref_receiver &&
                        normalize_direct_type(arg.type) ==
                            normalize_direct_type(capture_type)) {
                        reject("moved into a call");
                    }
                }
            }
        }
    }
}


// ---- Borrow-closure escape proof ----------------------------------
//
// A borrow-capture closure's environment lives in its creator's
// frame and views the owners' bits, so the closure value must
// not outlive the creator frame or any owner. The frontend
// already rejects returning or storing a borrow closure literal
// or binding (sema CAT0114 for a direct store in any scope,
// ownership CAT0202 for an outer-scope carrier), but the value
// can still escape through a `fn(A) -> R` parameter (the callee
// stores or returns it; probed: the stored closure then calls
// through a dangling stack environment). Admission
// therefore tracks every identity derived from the creation
// (result temp, local slots it is stored into, phi results) and
// admits only uses that cannot escape: a direct call, a drop or
// discard, a store into a local slot, or a pass to a parameter
// proven non-escaping by the same tracking (fixpoint over the
// whole program, so forwarding and recursion are admitted).
// Every other use -- return, field/index/payload store, capture
// by another closure, a builtin or foreign call, any other
// operand position -- is an escape and rejects as a coded
// CAT0202 user diagnostic (reject_borrow_escape below), not as
// an unnamed backend-subset rejection: escaping a borrow
// closure is a semantic rule, not a staged lowering. A call
// or forwarding pass reachable from an owner's drop without
// passing the creation again (loop re-creation refreshes the
// environment) is likewise an escape: the owner may already be
// gone. The tracking is flow-sensitive per literal (see
// derived_value_escapes): a slot rebound to another closure
// stops carrying this creation's identity, so two literals
// sharing one slot in sequence neither poison nor launder
// each other, while an alias taken before the rebind and a
// branch that keeps the borrow literal still prove the escape.
using ParamEscapeMap =
    std::map<std::pair<std::string, std::size_t>, bool>;

bool is_fn_param_type(const std::string& type) {
    const std::string normalized = normalize_direct_type(type);
    return starts_with(normalized, "fn(") ||
        starts_with(normalized, "ref fn(") ||
        starts_with(normalized, "ref mut fn(");
}

std::string value_identity(const LirValue& value) {
    return binding_identity(value.bindingKey, value.text);
}

struct DerivedUse {
    std::size_t block = 0;
    std::size_t inst = 0;
};


// Literal branch conditions (including `not` of a literal via
// a temp) take only one edge, exactly as the MIR CFG the
// frontend param-escape summary judges (mir_cfg.cpp, definite
// assignment 2026-12-22) and as admission's own ownership
// join prunes. Without the same pruning here a store in a
// constant-dead branch (`if false { fs.push(f) }`) passed
// `check` and rejected only at build: the summary never
// judged the unreachable block, admission judged it.
std::optional<bool> literal_branch_condition(
    const LirFunction& function, const LirValue& condition) {
    if (condition.text == "true") return true;
    if (condition.text == "false") return false;
    for (const LirBlock& block : function.blocks) {
        for (const LirInst& inst : block.insts) {
            if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                if (unary->result == condition.text &&
                    unary->op == "not" &&
                    (unary->operand.text == "true" ||
                     unary->operand.text == "false")) {
                    return unary->operand.text == "false";
                }
            }
        }
    }
    return std::nullopt;
}

// Tracks identities derived from `seed` inside `function`.
// Returns true when a derived value escapes; call/forwarding
// use positions are collected in `uses` when requested.
//
// Flow-sensitive per literal, mirroring the MIR summary: the
// derived identities are a may-set over the CFG, generated at
// the creation instruction (or at entry for a parameter seed),
// propagated through local-slot stores and phi inputs, and
// killed when a slot is rebound to a value that is not
// derived. A slot reused for another closure therefore keeps
// the two literals' fates separate -- the borrow literal that
// is only called does not poison the `move` literal stored
// after the rebind (including for the owner-drop reachability
// below: a call of the rebound slot is not a derived use), and
// the `move` literal stored first does not launder the borrow
// literal stored after it. Branch merges union the may-set,
// loop back edges carry it around, phi inputs are judged on
// the predecessor edge they arrive on, and an alias taken
// before the rebind keeps its own derived identity. Blocks no
// CFG path reaches are not judged.
bool derived_value_escapes(
    const DirectProgram& program, const LirFunction& function,
    const std::string& seed,
    const std::optional<std::pair<std::size_t, std::size_t>>& creation,
    const ParamEscapeMap& param_escapes,
    std::vector<DerivedUse>* uses) {
    const std::size_t blocks = function.blocks.size();
    if (blocks == 0) {
        return false;
    }
    std::unordered_map<std::string, std::size_t> block_indices;
    for (std::size_t b = 0; b < blocks; ++b) {
        block_indices.emplace(function.blocks[b].label, b);
    }
    struct Edge {
        std::size_t from = 0;
        std::size_t to = 0;
        std::vector<std::string> kill;
    };
    std::vector<Edge> edges;
    std::vector<std::vector<std::size_t>> predecessors(blocks);
    const auto add_edge = [&](std::size_t from, const std::string& label,
                              std::vector<std::string> kill) {
        const auto found = block_indices.find(label);
        if (found == block_indices.end()) {
            return;
        }
        predecessors[found->second].push_back(edges.size());
        edges.push_back(Edge{from, found->second, std::move(kill)});
    };
    for (std::size_t b = 0; b < blocks; ++b) {
        const LirBlock& block = function.blocks[b];
        if (block.insts.empty()) {
            if (b + 1 < blocks) {
                predecessors[b + 1].push_back(edges.size());
                edges.push_back(Edge{b, b + 1, {}});
            }
            continue;
        }
        const LirInst& last = block.insts.back();
        if (const auto* branch = std::get_if<LirBranchInst>(&last)) {
            const auto literal =
                literal_branch_condition(function, branch->condition);
            if (literal != std::optional<bool>(false)) {
                add_edge(b, branch->trueLabel, {});
            }
            if (literal != std::optional<bool>(true)) {
                add_edge(b, branch->falseLabel, {});
            }
        } else if (const auto* go = std::get_if<LirGotoInst>(&last)) {
            add_edge(b, go->targetLabel, {});
        } else if (const auto* sw = std::get_if<LirSwitchInst>(&last)) {
            for (const LirSwitchCase& item : sw->cases) {
                std::vector<std::string> kill;
                for (std::size_t i = 0; i < item.bindings.size(); ++i) {
                    kill.push_back(binding_identity(
                        i < item.bindingKeys.size()
                            ? item.bindingKeys[i]
                            : std::string{},
                        item.bindings[i]));
                }
                add_edge(b, item.targetLabel, std::move(kill));
            }
            add_edge(b, sw->defaultLabel, {});
        } else if (const auto* try_inst = std::get_if<LirTryInst>(&last)) {
            // Payload bindings are fresh values extracted from a
            // scrutinee whose own derived use is an escape at
            // the try instruction.
            add_edge(
                b, try_inst->successLabel,
                {binding_identity(
                    try_inst->okBindingKey, try_inst->okName)});
            add_edge(
                b, try_inst->failLabel,
                {binding_identity(
                    try_inst->failBindingKey, try_inst->failName)});
        } else if (const auto* iter = std::get_if<LirIterNextInst>(&last)) {
            std::vector<std::string> kill;
            if (!iter->itemName.empty()) {
                kill.push_back(binding_identity(
                    iter->itemBindingKey, iter->itemName));
            }
            if (!iter->indexName.empty()) {
                kill.push_back(binding_identity(
                    iter->indexBindingKey, iter->indexName));
            }
            add_edge(b, iter->bodyLabel, kill);
            add_edge(b, iter->exitLabel, std::move(kill));
        } else if (const auto* br = std::get_if<LirBreakInst>(&last)) {
            add_edge(b, br->targetLabel, {});
        } else if (const auto* cont = std::get_if<LirContinueInst>(&last)) {
            add_edge(b, cont->targetLabel, {});
        } else if (
            std::get_if<LirReturnInst>(&last) == nullptr &&
            std::get_if<LirDefectInst>(&last) == nullptr &&
            b + 1 < blocks) {
            // Fallthrough. A bounds-check fail block holds only
            // a defect instruction, so no derived use can hide
            // on that edge; it is not followed, exactly as the
            // owner-drop successor walk treats it.
            predecessors[b + 1].push_back(edges.size());
            edges.push_back(Edge{b, b + 1, {}});
        }
    }
    std::vector<char> reachable(blocks, 0);
    std::vector<std::size_t> stack{0};
    reachable[0] = 1;
    std::vector<std::vector<std::size_t>> successors(blocks);
    for (std::size_t e = 0; e < edges.size(); ++e) {
        successors[edges[e].from].push_back(e);
    }
    while (!stack.empty()) {
        const std::size_t b = stack.back();
        stack.pop_back();
        for (const std::size_t e : successors[b]) {
            if (!reachable[edges[e].to]) {
                reachable[edges[e].to] = 1;
                stack.push_back(edges[e].to);
            }
        }
    }

    using Derived = std::unordered_set<std::string>;
    std::vector<Derived> in(blocks), out(blocks);
    const auto edge_out = [&](const Edge& edge) {
        Derived derived = out[edge.from];
        for (const std::string& identity : edge.kill) {
            derived.erase(identity);
        }
        return derived;
    };
    // One instruction's gen/kill step. Definitions kill: a
    // slot store or result temp holds the derived value exactly
    // when its source does. Phi results are defined at block
    // entry (below), in parallel, from predecessor edges.
    const auto step = [&](Derived& derived, std::size_t b,
                          std::size_t i) {
        const LirInst& inst = function.blocks[b].insts[i];
        if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
            if (!store->throughBorrow) {
                const std::string target = binding_identity(
                    store->targetBindingKey, store->target);
                if (derived.contains(value_identity(store->value))) {
                    derived.insert(target);
                } else {
                    derived.erase(target);
                }
            }
            // A store through a borrow writes the pointee, not
            // the slot identity; the value itself is classified
            // as an escape below when derived.
        } else if (const auto* object = std::get_if<LirObjectInst>(&inst)) {
            derived.erase(
                binding_identity(object->bindingKey, object->name));
        } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
            if (call->result.has_value()) {
                if (creation.has_value() && creation->first == b &&
                    creation->second == i) {
                    derived.insert(seed);
                } else {
                    derived.erase(*call->result);
                }
            }
        } else if (const auto* field = std::get_if<LirFieldInst>(&inst)) {
            derived.erase(field->result);
        } else if (const auto* index = std::get_if<LirIndexInst>(&inst)) {
            derived.erase(index->result);
        } else if (
            const auto* choice = std::get_if<LirChoiceMakeInst>(&inst)) {
            derived.erase(choice->result);
        } else if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
            derived.erase(unary->result);
        } else if (const auto* binary = std::get_if<LirBinaryInst>(&inst)) {
            derived.erase(binary->result);
        } else if (
            const auto* range = std::get_if<LirStrRangeViewInst>(&inst)) {
            derived.erase(range->result);
        } else if (const auto* scan = std::get_if<LirScanInitInst>(&inst)) {
            if (!scan->itemName.empty()) {
                derived.erase(
                    binding_identity(scan->itemBindingKey, scan->itemName));
            }
            if (!scan->indexName.empty()) {
                derived.erase(binding_identity(
                    scan->indexBindingKey, scan->indexName));
            }
        }
    };
    // Phi definitions at block entry, in parallel: a result is
    // derived exactly when an input's identity is derived on
    // the predecessor edge that input arrives on.
    const auto apply_phis = [&](Derived& derived, std::size_t b) {
        for (const LirInst& inst : function.blocks[b].insts) {
            const auto* phi = std::get_if<LirPhiInst>(&inst);
            if (phi == nullptr) {
                continue;
            }
            bool phi_derived = false;
            for (const LirPhiInput& input : phi->inputs) {
                const auto pred = block_indices.find(input.label);
                if (pred == block_indices.end()) {
                    if (derived.contains(value_identity(input.value))) {
                        phi_derived = true;
                    }
                    continue;
                }
                for (const std::size_t e : predecessors[b]) {
                    if (edges[e].from == pred->second &&
                        edge_out(edges[e]).contains(
                            value_identity(input.value))) {
                        phi_derived = true;
                    }
                }
            }
            if (phi_derived) {
                derived.insert(phi->result);
            } else {
                derived.erase(phi->result);
            }
        }
    };
    // Block transfer: phi definitions first, then the
    // sequential steps.
    const auto transfer = [&](std::size_t b) {
        Derived derived = in[b];
        apply_phis(derived, b);
        const LirBlock& block = function.blocks[b];
        for (std::size_t i = 0; i < block.insts.size(); ++i) {
            if (std::get_if<LirPhiInst>(&block.insts[i]) == nullptr) {
                step(derived, b, i);
            }
        }
        return derived;
    };
    // Forward may-dataflow to the least fixpoint; every
    // transfer is a positive boolean function of its inputs,
    // so growing in/out by union converges there.
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t b = 0; b < blocks; ++b) {
            if (!reachable[b]) {
                continue;
            }
            Derived next_in;
            if (b == 0 && !creation.has_value()) {
                next_in.insert(seed);
            }
            for (const std::size_t e : predecessors[b]) {
                if (!reachable[edges[e].from]) {
                    continue;
                }
                Derived pred = edge_out(edges[e]);
                next_in.insert(pred.begin(), pred.end());
            }
            const std::size_t in_before = in[b].size();
            in[b].insert(next_in.begin(), next_in.end());
            if (in[b].size() != in_before) {
                changed = true;
            }
            Derived next_out = transfer(b);
            const std::size_t out_before = out[b].size();
            out[b].insert(next_out.begin(), next_out.end());
            if (out[b].size() != out_before) {
                changed = true;
            }
        }
    }

    // Final classification pass over reachable blocks with the
    // derived set at each instruction point. Phi inputs are
    // local-slot stores on their predecessor edge (judged in
    // the transfer), never an escape by themselves.
    for (std::size_t b = 0; b < blocks; ++b) {
        if (!reachable[b]) {
            continue;
        }
        const LirBlock& block = function.blocks[b];
        Derived derived = in[b];
        apply_phis(derived, b);
        for (std::size_t i = 0; i < block.insts.size(); ++i) {
            const LirInst& inst = block.insts[i];
            const auto is_derived = [&](const LirValue& value) {
                return derived.contains(value_identity(value));
            };
            bool use_here = false;
            if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                if (store->throughBorrow && is_derived(store->value)) {
                    return true;
                }
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                const std::string tag = call->builtinTag.value_or("");
                if (tag == "Closure.call" &&
                    call->builtinReceiver.has_value() &&
                    is_derived(*call->builtinReceiver)) {
                    use_here = true;
                } else if (
                    call->builtinReceiver.has_value() &&
                    is_derived(*call->builtinReceiver)) {
                    return true;
                }
                for (std::size_t a = 0; a < call->args.size(); ++a) {
                    if (!is_derived(call->args[a])) {
                        continue;
                    }
                    const LirFunction* callee =
                        tag.empty() ? resolve_direct_callee(
                                          program, call->callee,
                                          call->calleeSymbol)
                                    : nullptr;
                    bool forwarded = false;
                    if (callee != nullptr && a < callee->params.size()) {
                        const auto found = param_escapes.find(
                            {callee->linkage.symbol, a});
                        forwarded = found != param_escapes.end() &&
                            !found->second;
                    }
                    if (forwarded) {
                        use_here = true;
                    } else {
                        return true;
                    }
                }
            } else if (const auto* ret = std::get_if<LirReturnInst>(&inst)) {
                if (is_derived(ret->value)) {
                    return true;
                }
            } else if (
                const auto* field = std::get_if<LirStoreFieldInst>(&inst)) {
                if (is_derived(field->object) || is_derived(field->value)) {
                    return true;
                }
            } else if (
                const auto* index = std::get_if<LirStoreIndexInst>(&inst)) {
                if (is_derived(index->object) || is_derived(index->index) ||
                    is_derived(index->value)) {
                    return true;
                }
            } else if (
                const auto* choice = std::get_if<LirChoiceMakeInst>(&inst)) {
                for (const LirValue& payload : choice->payloads) {
                    if (is_derived(payload)) {
                        return true;
                    }
                }
            } else if (
                const auto* branch = std::get_if<LirBranchInst>(&inst)) {
                if (is_derived(branch->condition)) {
                    return true;
                }
            } else if (const auto* sw = std::get_if<LirSwitchInst>(&inst)) {
                if (is_derived(sw->value)) {
                    return true;
                }
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
                if (is_derived(try_inst->value)) {
                    return true;
                }
            } else if (
                const auto* scan = std::get_if<LirScanInitInst>(&inst)) {
                if (is_derived(scan->iterable)) {
                    return true;
                }
            } else if (
                const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                if (is_derived(iter->iterable)) {
                    return true;
                }
            } else if (const auto* field = std::get_if<LirFieldInst>(&inst)) {
                if (is_derived(field->object)) {
                    return true;
                }
            } else if (const auto* index = std::get_if<LirIndexInst>(&inst)) {
                if (is_derived(index->object) || is_derived(index->index)) {
                    return true;
                }
            } else if (
                const auto* range = std::get_if<LirStrRangeViewInst>(&inst)) {
                if (is_derived(range->receiver) || is_derived(range->range)) {
                    return true;
                }
            } else if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                if (is_derived(unary->operand)) {
                    return true;
                }
            } else if (
                const auto* binary = std::get_if<LirBinaryInst>(&inst)) {
                if (is_derived(binary->left) || is_derived(binary->right)) {
                    return true;
                }
            } else if (
                const auto* bounds =
                    std::get_if<LirBoundsCheckInst>(&inst)) {
                if (bounds->receiver.has_value() &&
                    is_derived(*bounds->receiver)) {
                    return true;
                }
                for (const LirValue& arg : bounds->args) {
                    if (is_derived(arg)) {
                        return true;
                    }
                }
            }
            // Discard/drop/object/drop-flag/goto/break/
            // continue/defect/phi carry no derived value operand
            // that can escape.
            if (use_here && uses != nullptr) {
                uses->push_back(DerivedUse{b, i});
            }
            if (std::get_if<LirPhiInst>(&inst) == nullptr) {
                step(derived, b, i);
            }
        }
    }
    return false;
}

// Fixpoint: a `fn` parameter escapes when the value derived
// from it escapes inside its function. Starting from
// non-escaping and only marking escapes keeps forwarding and
// (mutual) recursion admitted while a storing/returning
// callee poisons every parameter that forwards to it.
ParamEscapeMap compute_param_escapes(const DirectProgram& program) {
    ParamEscapeMap escapes;
    for (const LirFunction* function : program.functions) {
        for (std::size_t i = 0; i < function->params.size(); ++i) {
            if (is_fn_param_type(function->params[i].type)) {
                escapes[{function->linkage.symbol, i}] = false;
            }
        }
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (const LirFunction* function : program.functions) {
            for (std::size_t i = 0; i < function->params.size(); ++i) {
                const auto key = std::make_pair(function->linkage.symbol, i);
                const auto found = escapes.find(key);
                if (found == escapes.end() || found->second) {
                    continue;
                }
                const std::string seed = binding_identity(
                    function->params[i].bindingKey, function->params[i].name);
                if (derived_value_escapes(
                        program, *function, seed, std::nullopt,
                        escapes, nullptr)) {
                    found->second = true;
                    changed = true;
                }
            }
        }
    }
    return escapes;
}

// True when a derived use is reachable from an owner drop
// without passing the creation again: on that path the owner
// may already be dropped when the closure is called.
bool use_reachable_after_owner_drop(
    const LirFunction& function, DerivedUse creation,
    const std::unordered_set<std::string>& owner_identities,
    const std::vector<DerivedUse>& uses) {
    if (uses.empty()) {
        return false;
    }
    std::unordered_map<std::string, std::size_t> block_indices;
    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
        block_indices.emplace(function.blocks[b].label, b);
    }
    const auto successors = [&](std::size_t b, std::size_t i,
                                std::vector<DerivedUse>& out) {
        const LirBlock& block = function.blocks[b];
        if (i + 1 < block.insts.size()) {
            out.push_back(DerivedUse{b, i + 1});
            return;
        }
        const auto jump = [&](const std::string& label) {
            const auto found = block_indices.find(label);
            if (found != block_indices.end()) {
                out.push_back(DerivedUse{found->second, 0});
            }
        };
        if (block.insts.empty()) {
            if (b + 1 < function.blocks.size()) {
                out.push_back(DerivedUse{b + 1, 0});
            }
            return;
        }
        const LirInst& last = block.insts.back();
        if (const auto* branch = std::get_if<LirBranchInst>(&last)) {
            const auto literal =
                literal_branch_condition(function, branch->condition);
            if (literal != std::optional<bool>(false)) {
                jump(branch->trueLabel);
            }
            if (literal != std::optional<bool>(true)) {
                jump(branch->falseLabel);
            }
        } else if (const auto* go = std::get_if<LirGotoInst>(&last)) {
            jump(go->targetLabel);
        } else if (const auto* sw = std::get_if<LirSwitchInst>(&last)) {
            for (const LirSwitchCase& item : sw->cases) {
                jump(item.targetLabel);
            }
            jump(sw->defaultLabel);
        } else if (const auto* try_inst = std::get_if<LirTryInst>(&last)) {
            jump(try_inst->successLabel);
            jump(try_inst->failLabel);
        } else if (const auto* iter = std::get_if<LirIterNextInst>(&last)) {
            jump(iter->bodyLabel);
            jump(iter->exitLabel);
        } else if (const auto* br = std::get_if<LirBreakInst>(&last)) {
            jump(br->targetLabel);
        } else if (const auto* cont = std::get_if<LirContinueInst>(&last)) {
            jump(cont->targetLabel);
        } else if (std::get_if<LirReturnInst>(&last) == nullptr &&
                   b + 1 < function.blocks.size()) {
            out.push_back(DerivedUse{b + 1, 0});
        }
    };
    std::unordered_set<std::size_t> use_keys;
    for (const DerivedUse& use : uses) {
        use_keys.insert(use.block * 100000 + use.inst);
    }
    std::vector<DerivedUse> work;
    std::unordered_set<std::size_t> visited;
    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
        const LirBlock& block = function.blocks[b];
        for (std::size_t i = 0; i < block.insts.size(); ++i) {
            const auto* drop = std::get_if<LirDropInst>(&block.insts[i]);
            if (drop != nullptr &&
                owner_identities.contains(
                    binding_identity(drop->bindingKey, drop->name))) {
                work.push_back(DerivedUse{b, i});
            }
        }
    }
    while (!work.empty()) {
        const DerivedUse at = work.back();
        work.pop_back();
        if (!visited.insert(at.block * 100000 + at.inst).second) {
            continue;
        }
        std::vector<DerivedUse> next;
        successors(at.block, at.inst, next);
        for (const DerivedUse& step : next) {
            if (step.block == creation.block && step.inst == creation.inst) {
                continue; // re-creation refreshes the environment
            }
            if (use_keys.contains(step.block * 100000 + step.inst)) {
                return true;
            }
            work.push_back(step);
        }
    }
    return false;
}

[[noreturn]] void reject_borrow_escape(
    const FunctionContext& context, const std::string& tag) {
    (void)tag;
    // A user error, not a backend-subset boundary: throw the
    // same coded diagnostic framing the frontend ownership pass
    // gives this escape (CAT0202, span, tutor help), so `build`
    // and `claw llvm` print it like any other diagnostic and
    // the driver does not append its subset wording. The span
    // is the closure creation instruction; the path is the
    // defining module's source file when the driver supplied
    // one, else empty (the driver falls back to the entry).
    const std::size_t line = context.inst_span.line
        ? context.inst_span.line
        : context.function.spanLine;
    const std::size_t column = context.inst_span.line
        ? context.inst_span.column
        : context.function.spanColumn;
    std::string path;
    if (const auto found = context.program.module_paths.find(
            context.function.moduleName);
        found != context.program.module_paths.end()) {
        path = found->second;
    }
    throw DiagnosticError(
        "borrow-capture closure escape",
        {Diagnostic(
            "ownership",
            "This borrow-capture closure escapes its owner: it is "
            "stored, returned, captured, or called after a "
            "captured owner is gone, so it may be called through "
            "a dangling environment. Hint: write `move |...| ...` "
            "to take ownership of the captures, or keep the "
            "closure local and only call it (or pass it to a "
            "parameter that only calls it).",
            SourceSpan{line, column, 1}, path,
            DiagnosticSeverity::Error, std::string{},
            std::vector<DiagnosticLabel>{}, "CAT0202")});
}

void validate_borrow_escape(
    FunctionContext& context, const LirCallInst& call,
    const std::string& tag) {
    if (call.args.empty() || !call.result.has_value()) {
        return; // non-capturing: no environment, escape is safe
    }
    const ParamEscapeMap param_escapes =
        compute_param_escapes(context.program);
    std::vector<DerivedUse> uses;
    if (derived_value_escapes(
            context.program, context.function, *call.result,
            std::pair<std::size_t, std::size_t>{
                context.block_index, context.inst_index},
            param_escapes, &uses)) {
        reject_borrow_escape(context, tag);
    }
    std::unordered_set<std::string> owners;
    for (const LirValue& capture : call.args) {
        owners.insert(value_identity(capture));
    }
    const DerivedUse creation{context.block_index, context.inst_index};
    if (use_reachable_after_owner_drop(
            context.function, creation, owners, uses)) {
        reject_borrow_escape(context, tag);
    }
}

void validate_closure_create(
    FunctionContext& context, const LirCallInst& call, const std::string& tag) {
    const bool is_move = tag == "Closure.create_move";
    if (call.builtinReceiver.has_value() || !call.result.has_value()) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' must bind a result and take no receiver value.");
    }
    const DirectTypeInfo result =
        require_admitted_type(context, call.type, "builtin result");
    if (result.kind != DirectTypeKind::Fn) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' result type '" + call.type +
            "' is not a supported `fn(A) -> R` closure type (scalar/Str "
            "parameters and a scalar/Str/Unit return). Hint: keep the "
            "closure signature scalar, or use a named `fn` today.");
    }
    const LirFunction* outlined =
        resolve_direct_callee(context.program, call.callee, call.calleeSymbol);
    if (outlined == nullptr || !starts_with(outlined->name, "closure#")) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' does not name an outlined closure body.");
    }
    if (outlined->params.size() !=
        call.args.size() + result.fn_param_types.size()) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' outlined body takes " +
            std::to_string(outlined->params.size()) +
            " parameters for " + std::to_string(call.args.size()) +
            " captures and " +
            std::to_string(result.fn_param_types.size()) +
            " closure parameters.");
    }
    bool any_owned_capture = false;
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        const LirValue& capture = call.args[i];
        const std::string capture_type = normalize_direct_type(capture.type);
        const bool mutated = starts_with(capture_type, "ref mut ");
        const std::string inner_type = strip_direct_ref(capture_type);
        const auto inner = resolve_direct_type(context.program, inner_type);
        std::unordered_set<std::string> visiting;
        // Borrow and move captures admit the same value types:
        // plain or owned/aggregate without borrowed storage
        // anywhere inside. They differ in ownership, not in
        // what may be captured: a borrow environment views the
        // owner's bits and drops nothing (non-escape is proven
        // below), a move environment owns its slots. A mutated
        // capture is spelled `ref mut T` into its environment
        // slot and exists only for `move`; a borrow capture
        // spelled `ref`/`ref mut` is a carrier capture, which
        // is borrowed storage and stays staged. The one borrow
        // exception is a top-level `Span` capture: the span
        // fat pointer is copied into the stack environment
        // like any plain bits, the frontend guard keeps the
        // owner unmutated while the closure is live, and
        // validate_borrow_escape proves the closure cannot
        // outlive the span or its owner. A `move` capture of
        // a Span may escape into an owned environment, so it
        // stays staged, as does borrowed storage nested
        // inside an aggregate.
        const bool span_borrow_capture = !is_move &&
            inner.has_value() && inner->kind == DirectTypeKind::Span;
        const bool admitted = inner.has_value() &&
            inner->size_bytes != 0 &&
            (is_move ? (!is_direct_ref_type(capture_type) || mutated)
                     : !is_direct_ref_type(capture_type)) &&
            (span_borrow_capture ||
             !contains_borrowed_storage(
                 context.program, inner_type, visiting));
        if (!admitted) {
            reject_staged_capture(context, tag, capture.type, is_move);
        }
        any_owned_capture = any_owned_capture || inner->owned_drop;
        if (mutated && starts_with(context.function.name, "closure#")) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' mutated capture '" + capture.text +
                "' inside another closure is not supported by the "
                "native backend yet: nested mutated captures are "
                "staged. Hint: mutate a scalar in the outer function "
                "and capture it by `move` there today.");
        }
        validate_value(context, capture, inner_type, "closure capture");
        if (normalize_direct_type(outlined->params[i].type) != capture_type) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' capture '" + capture.text + "' type '" + capture.type +
                "' does not match the outlined body parameter type '" +
                outlined->params[i].type + "'.");
        }
        if (!mutated) {
            validate_capture_use(
                context, *outlined, i, inner_type, inner->owned_drop);
        }
    }
    for (std::size_t i = 0; i < result.fn_param_types.size(); ++i) {
        const LirParam& param = outlined->params[call.args.size() + i];
        if (normalize_direct_type(param.type) != result.fn_param_types[i]) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' outlined body parameter '" + param.name + "' type '" +
                param.type + "' does not match the closure type '" +
                call.type + "'.");
        }
    }
    if (normalize_direct_type(outlined->returnType) != result.fn_return_type) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' outlined body return type '" + outlined->returnType +
            "' does not match the closure type '" + call.type + "'.");
    }
    if (!is_move && any_owned_capture && result.fn_return_type == "Str") {
        // A Str result views the captured owner's storage; the
        // caller could keep it past the owner's scope, which
        // this proof does not track. Returning owned text is a
        // staged signature, so name the boundary.
        reject_admission(context.where() + ": builtin '" + tag +
            "' borrow-capture closure returning `Str` from an "
            "owned capture is not supported by the native backend "
            "yet: the returned view would point into the captured "
            "owner, which the caller could keep after the owner "
            "drops. Hint: return a scalar such as the length, or "
            "print the text inside the closure today.");
    }
    if (!is_move) {
        validate_borrow_escape(context, call, tag);
    }
}

void validate_closure_call(FunctionContext& context, const LirCallInst& call) {
    if (!call.builtinReceiver.has_value()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' has no closure receiver value.");
    }
    const LirValue& receiver = *call.builtinReceiver;
    // A borrowed closure receiver (`ref fn(A) -> R` through a
    // `ref Holder` field or a ref parameter) calls through a copy
    // of the fat pointer; the signature is the inner type.
    const DirectTypeInfo receiver_type = require_admitted_type(
        context, strip_direct_ref(normalize_direct_type(receiver.type)),
        "closure receiver");
    if (receiver_type.kind != DirectTypeKind::Fn) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' receiver type '" + receiver.type +
            "' is not a supported `fn(A) -> R` closure type (scalar/Str "
            "parameters and a scalar/Str/Unit return).");
    }
    validate_value(context, receiver, receiver.type, "closure receiver");
    if (call.args.size() != receiver_type.fn_param_types.size()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' passes " +
            std::to_string(call.args.size()) +
            " argument(s) to a closure taking " +
            std::to_string(receiver_type.fn_param_types.size()) + ".");
    }
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        validate_value(
            context, call.args[i], receiver_type.fn_param_types[i],
            "closure call argument");
    }
    if (!direct_types_compatible(call.type, receiver_type.fn_return_type)) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' declares type '" + call.type +
            "' but the closure returns '" + receiver_type.fn_return_type +
            "'.");
    }
    if (receiver_type.fn_return_type == "Unit" && call.result.has_value()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' binds a result from a Unit return.");
    }
    if (receiver_type.fn_return_type != "Unit" && !call.result.has_value()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' does not bind its result.");
    }
}

} // namespace

void validate_closure_builtin(
    FunctionContext& context, const LirCallInst& call, const std::string& tag) {
    if (tag == "Closure.create" || tag == "Closure.create_move") {
        validate_closure_create(context, call, tag);
        return;
    }
    if (tag == "Closure.call") {
        validate_closure_call(context, call);
        return;
    }
    reject_admission(context.where() + ": builtin '" + tag +
        "' is not supported by the native backend yet: closure "
        "lowering admits plain and owned/aggregate borrow "
        "captures that stay local, owned/aggregate `move` "
        "captures, and scalar/Str signatures in this slice. "
        "Hint: use a named `fn` today.");
}

} // namespace admission_detail

} // namespace claw::codegen::direct
