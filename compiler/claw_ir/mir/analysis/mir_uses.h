#pragma once

// Operand-use classification shared by the MIR move and borrow
// analyses: one instruction becomes a short ordered list of events
// (read / borrow / borrow-mut / move / mutate / define / drop) over
// tracked binding keys.
//
// Classification rules, mirroring the AST ownership pass:
//   - an explicit `ref` / `ref mut` operand carries its use kind
//     from lowering and always wins;
//   - in a consuming position (binding init, store value, return,
//     choice payload, field/index store value) an owned place moves,
//     a `ref` place creates a new shared borrow of its root, and a
//     `ref mut` place creates a new exclusive borrow of its root
//     (borrow bindings are never themselves moved);
//   - a call argument follows the callee parameter kind when the
//     callee resolves inside the program (owned parameter moves,
//     `ref` / `ref mut` parameter borrows, including the implicit
//     borrow of an owned argument); builtin, foreign, and otherwise
//     unresolved callees classify arguments as reads and are counted
//     as untracked so the gap stays visible;
//   - discard, branch condition, unary/binary operands, field/index
//     objects, pick/try/scan scrutinees are reads: the AST pass does
//     not consume them there either (pick/try payload consumption is
//     not inferred; see the move analysis header);
//   - store-field / store-index objects and through-borrow store
//     targets mutate their place; a plain store target redefines it.
//
// Events with an empty binding key name temporaries; analyses that
// track bindings skip them, but borrow provenance uses the value
// text to follow a borrow through a result slot.

#include "claw_ir/mir/mir.h"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace claw::frontend::mir_analysis {

// Callee signatures by module-qualified symbol (MirFunction linkage
// symbol, matching MirCallInst::calleeSymbol).
struct MirSignatures {
    std::unordered_map<std::string, const MirFunction*> bySymbol;
};

MirSignatures buildMirSignatures(const MirProgram& program);

enum class MirEventKind {
    Read,
    Borrow,
    BorrowMut,
    Move,
    Mutate,
    Define,
    Drop,
};

struct MirOperandEvent {
    MirEventKind kind = MirEventKind::Read;
    // Tracked binding identity; empty for temporaries/literals.
    std::string key;
    std::string name;
    // Operand spelling (temp slot name for provenance chaining).
    std::string valueText;
    MirPlaceKind placeKind = MirPlaceKind::Unknown;
    IrSpan span;
    // Define only: false for a binding declared without an init.
    bool initialized = true;
    // Define only: a store redefining an existing place, as opposed
    // to a fresh binding declaration.
    bool redefine = false;
    // Borrow/BorrowMut that creates a named borrow: the created
    // binding key (empty when the borrow lands in a temp slot, whose
    // name is createsName) so provenance can be recorded.
    std::string createsKey;
    std::string createsName;
    // Borrow event that only records where a call result borrow
    // came from; the borrow itself was already counted at the
    // argument, so conflict/liveness scans skip this event.
    bool provenanceOnly = false;
};

// Ordered events for one instruction. When untrackedCallArgs is
// given, call arguments whose callee does not resolve inside the
// program (and which could have moved an owned place) are added.
std::vector<MirOperandEvent> mirInstEvents(
    const MirInst& inst,
    const MirSignatures& signatures,
    size_t* untrackedCallArgs = nullptr);

} // namespace claw::frontend::mir_analysis
