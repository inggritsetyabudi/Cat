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
//   - a call argument (and the builtin receiver) follows the
//     parameter kind lowering stamped from the resolved signature
//     (MirCallInst::argParamKinds / receiverParamKind), falling
//     back to the callee MirFunction when it resolves inside the
//     program: an owned parameter moves, a `ref` / `ref mut`
//     parameter borrows (including the implicit borrow of an owned
//     argument), a plain parameter (print, f-string interpolation)
//     only reads, and a carrier parameter borrows shared. This
//     covers builtin, foreign, closure, and print calls, not only
//     resolved user callees; a parameter kind lowering could not
//     stamp stays a read and is counted untracked so the remaining
//     gap stays visible;
//   - a pick/try scrutinee lowering stamped consuming
//     (MirPickInst/MirTryInst::consumesScrutinee) moves when the
//     scrutinee place is owned; an unstamped scrutinee (plain
//     payload pick, the `is` test) is a read. A scan over a
//     Vec/Array/Span/Set/Map/Queue/Str iterable borrows the
//     owner shared for
//     the body, with the item binding as the borrow carrier;
//   - a ref/ref mut/carrier pick or try payload inherits the
//     scrutinee's borrow provenance (token inheritance), a
//     choice/view-shape aggregate holds its borrow fields'
//     provenance, and a borrow-capture closure holds one
//     provenance source per capture; a carrier choice variant
//     with no borrow payload (`None`, `Fail(...)`) records
//     static provenance, so a payload-less rebind is a known
//     no-owner value in the borrow dataflow, not an unknown;
//     a borrow-carrying call result with no body-proven single
//     source (contract/generic-bound method, unproven export
//     summary) records one provenance source per borrow-typed
//     input (the candidate may-set lowering stamps), so a
//     rebind from such a call holds exactly the candidate
//     owners instead of looking unknown and keeping the
//     carrier's previous owner;
//   - discard, branch condition, unary/binary operands, and
//     field/index objects are reads;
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
    // Borrow creation for a scoped carrier (pick/try payload,
    // scan item): the carrier may borrow an anonymous temporary
    // scrutinee/iterable because the temporary owner lives for
    // the whole construct, so storing the carrier itself is not
    // an escape. Assigning it to an outer binding or returning
    // it still is.
    bool scopedCarrier = false;
    // Provenance only: the source place itself is a root (a
    // closure receiver slot whose environment a returned view
    // may point into), not only the borrow that place was
    // derived from. The borrow check suppresses it when the
    // receiver's creation proves no owned environment
    // (provenNoEnv below: a borrow/static/plain/carrier-only
    // capture literal), and keeps it for an unknown receiver
    // (parameter, field, container element, call result).
    bool rootPlace = false;
    // Provenance only: the source is an owned closure/element
    // environment created in a temp slot. Adopting it into an
    // Fn-carrying binding transfers the root to that binding;
    // adopting it into a borrow carrier is a temporary escape;
    // returning it transfers it to the caller.
    bool envOwned = false;
    // Provenance only: this creation proves the value holds
    // no owned environment a view could point into (closure
    // create with borrow/static/plain/carrier captures only).
    bool provenNoEnv = false;
    // Define/provenance target holds an Fn value somewhere in
    // its type spelling, so an envOwned source transfers to
    // the target place instead of escaping.
    bool fnCarrier = false;
    // Source operand is a storage-owner place (Vec/Array/Map/
    // Set/Queue/Arena/Pool) or an explicit ref place: a view
    // derived from it borrows that place itself, even when
    // the place's fn payload proved no capture roots (a
    // non-capturing `Vec[fn]` span guarded no owner in the
    // forward provenance state). A plain Fn source is not an
    // owner place: its proven no-env set stays rootless so
    // rebinding the slot under a derived view stays legal.
    bool ownerPlace = false;
    // Define only: the destination slot holds plain data, so
    // an initializer read through a borrow copied out and
    // the defined binding is not a borrow carrier, whatever
    // provenance the initializer temp carries.
    bool plainCopyOut = false;
    // Drop only: disposal drop of a scrutinee a consuming pick
    // already took ownership of (MirDropInst::afterConsume); not
    // a drop-after-move.
    bool consumedDrop = false;
    // Field/index path from the root place to the place this
    // event touches ("values", "rows.*"; empty = the whole root).
    // Borrow conflicts only fire on overlapping paths, so
    // mutating a disjoint field of a borrowed owner is legal.
    std::string path;
};

// Coverage counters for the shapes classification could not
// track, plus the scrutinee/scan shapes it now does. Counted in
// one pass only (the move analysis) so totals never double.
struct MirUseStats {
    size_t untrackedCallArgs = 0;
    size_t untrackedReceivers = 0;
    size_t scrutineeConsumes = 0;
    size_t scanBorrows = 0;
};

// Ordered events for one instruction. When stats is given, call
// arguments/receivers whose parameter kind is unknown (and which
// could have moved or borrowed an owned place) are counted
// untracked, and stamped scrutinee consumes / scan borrows are
// counted as tracked coverage.
std::vector<MirOperandEvent> mirInstEvents(
    const MirInst& inst,
    const MirSignatures& signatures,
    MirUseStats* stats = nullptr);

} // namespace claw::frontend::mir_analysis
