#include "claw_ir/mir/analysis/mir_uses.h"

#include <optional>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

MirSignatures buildMirSignatures(const MirProgram& program) {
    MirSignatures signatures;
    for (const MirModule& module : program.modules) {
        for (const MirDecl& decl : module.decls) {
            if (const auto* fn = std::get_if<MirFunction>(&decl);
                fn && !fn->linkage.symbol.empty()) {
                signatures.bySymbol.emplace(fn->linkage.symbol, fn);
            }
        }
    }
    return signatures;
}

namespace {

enum class Context {
    Read,
    Consume,
    CallArg,
};

MirEventKind classify(
    const MirValue& value,
    Context context,
    MirPlaceKind paramKind) {
    if (value.useKind == MirUseKind::Borrow) {
        return MirEventKind::Borrow;
    }
    if (value.useKind == MirUseKind::BorrowMut) {
        return MirEventKind::BorrowMut;
    }
    if (value.useKind == MirUseKind::Move) {
        return MirEventKind::Move;
    }
    if (context == Context::Consume) {
        switch (value.placeKind) {
            case MirPlaceKind::Owned: return MirEventKind::Move;
            case MirPlaceKind::Ref: return MirEventKind::Borrow;
            case MirPlaceKind::RefMut: return MirEventKind::BorrowMut;
            case MirPlaceKind::Plain:
            case MirPlaceKind::Carrier:
            case MirPlaceKind::Unknown: return MirEventKind::Read;
        }
    }
    if (context == Context::CallArg) {
        switch (paramKind) {
            case MirPlaceKind::Ref: return MirEventKind::Borrow;
            case MirPlaceKind::RefMut: return MirEventKind::BorrowMut;
            case MirPlaceKind::Owned:
                return value.placeKind == MirPlaceKind::Owned
                    ? MirEventKind::Move
                    : MirEventKind::Read;
            // A carrier parameter (Span, Maybe[ref Str]) holds a
            // shared borrow of the argument's owner for the call,
            // mirroring the AST acquireView on carrier arguments.
            case MirPlaceKind::Carrier: return MirEventKind::Borrow;
            case MirPlaceKind::Plain:
            case MirPlaceKind::Unknown: return MirEventKind::Read;
        }
    }
    return MirEventKind::Read;
}

// Storage-owner place or explicit ref place (see
// MirOperandEvent::ownerPlace): the type spelling names a
// container whose buffer a derived view points into, or an
// explicit `ref`/`ref mut` of any place.
bool ownerPlaceType(const std::string& type) {
    if (type.rfind("ref ", 0) == 0 ||
        type.rfind("ref mut ", 0) == 0 ||
        type.rfind("ref[", 0) == 0 ||
        type.rfind("ref mut[", 0) == 0) {
        return true;
    }
    static const char* const storageOwners[] = {
        "Vec[", "Array[", "Map[", "Set[",
        "Queue[", "Arena[", "Pool["};
    for (const char* prefix : storageOwners) {
        if (type.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

struct EventBuilder {
    std::vector<MirOperandEvent> events;
    IrSpan span;

    void value(
        const MirValue& operand,
        Context context,
        MirPlaceKind paramKind = MirPlaceKind::Unknown,
        const std::string& createsKey = {},
        const std::string& createsName = {},
        std::optional<MirEventKind> forcedKind = std::nullopt) {
        MirOperandEvent event;
        event.kind = forcedKind.value_or(
            classify(operand, context, paramKind));
        event.key = operand.bindingKey;
        event.name = operand.text;
        event.valueText = operand.text;
        event.placeKind = operand.placeKind;
        event.ownerPlace = ownerPlaceType(operand.type);
        event.span = span;
        if (event.kind == MirEventKind::Borrow ||
            event.kind == MirEventKind::BorrowMut) {
            event.createsKey = createsKey;
            event.createsName = createsName;
            if (event.key.empty() &&
                (!operand.borrowRootKey.empty() ||
                 !operand.borrowRootName.empty())) {
                event.key = operand.borrowRootKey;
                event.name = operand.borrowRootName;
                event.placeKind = operand.borrowRootKind;
                event.valueText = operand.borrowRootName;
                event.path = operand.borrowPath;
            }
        }
        events.push_back(std::move(event));
        // Borrowed temporary owners are dropped once this instruction
        // has consumed the borrow (same contract as drop analysis).
        for (const MirTemporaryDrop& owner : operand.borrowedOwners) {
            MirOperandEvent drop;
            drop.kind = MirEventKind::Drop;
            drop.key = owner.bindingKey;
            drop.name = owner.name;
            drop.valueText = owner.name;
            drop.span = span;
            events.push_back(std::move(drop));
        }
    }

    void simple(
        MirEventKind kind,
        const std::string& key,
        const std::string& name,
        MirPlaceKind placeKind = MirPlaceKind::Unknown) {
        MirOperandEvent event;
        event.kind = kind;
        event.key = key;
        event.name = name;
        event.valueText = name;
        event.placeKind = placeKind;
        event.span = span;
        events.push_back(std::move(event));
    }

    // Provenance-only borrow creation: records where a borrow
    // value came from (call result, pick/try payload, closure
    // capture, choice payload) without re-counting the borrow
    // itself in conflict/liveness scans. The source may be a
    // temp slot (valueText names it, chained by the borrow
    // check) or a projection root behind a temp.
    void provenance(
        const MirValue& source, bool mut,
        const std::string& createsKey, const std::string& createsName,
        bool scopedCarrier = false, bool rootPlace = false,
        bool envOwned = false, bool provenNoEnv = false,
        bool fnCarrier = false,
        const std::string& pathSuffix = std::string{}) {
        MirOperandEvent event;
        event.kind = mut ? MirEventKind::BorrowMut : MirEventKind::Borrow;
        event.key = source.bindingKey;
        event.name = source.text;
        event.valueText = source.text;
        event.placeKind = source.placeKind;
        event.span = span;
        event.createsKey = createsKey;
        event.createsName = createsName;
        event.provenanceOnly = true;
        event.scopedCarrier = scopedCarrier;
        event.rootPlace = rootPlace;
        event.envOwned = envOwned;
        event.provenNoEnv = provenNoEnv;
        event.fnCarrier = fnCarrier;
        event.ownerPlace = ownerPlaceType(source.type);
        if (event.key.empty() &&
            (!source.borrowRootKey.empty() ||
             !source.borrowRootName.empty())) {
            event.key = source.borrowRootKey;
            event.name = source.borrowRootName;
            event.placeKind = source.borrowRootKind;
            event.path = source.borrowPath;
        }
        if (!pathSuffix.empty()) {
            // The callee equation confines this source to a
            // field path of its root (`self.values`):
            // provenance names that path, so a disjoint
            // field mutation does not conflict.
            event.path = event.path.empty()
                ? pathSuffix
                : event.path + "." + pathSuffix;
        }
        events.push_back(std::move(event));
    }
};

bool inheritsBorrow(MirPlaceKind kind) {
    return kind == MirPlaceKind::Ref || kind == MirPlaceKind::RefMut ||
        kind == MirPlaceKind::Carrier;
}

// A borrow/carrier value whose place kind lowering did not
// stamp (a choice payload holding a method-call view temp,
// `Some(make().view())`): the type spelling still says the
// value borrows, so provenance must follow it or the carrier
// binding counts untracked and a temporary escape slips past.
bool borrowTypedValue(const MirValue& value) {
    // Lowering stamps the place kind of borrow-carrying
    // result temps (call/operator/field/index/choice), so
    // the spelling checks are the fallback for values whose
    // kind was not stamped: a plain `Str`, a scoped
    // `ref[s] Str`, and carrier spellings whose payload is
    // itself a view or span.
    return inheritsBorrow(value.placeKind) ||
        value.useKind == MirUseKind::Borrow ||
        value.useKind == MirUseKind::BorrowMut ||
        value.type == "Str" ||
        value.type.rfind("ref ", 0) == 0 ||
        value.type.rfind("ref mut ", 0) == 0 ||
        value.type.rfind("ref[", 0) == 0 ||
        value.type.rfind("ref mut[", 0) == 0 ||
        value.type.rfind("Span[", 0) == 0 ||
        value.type.rfind("Maybe[Str]", 0) == 0 ||
        value.type.rfind("Maybe[Span[", 0) == 0 ||
        value.type.find("[ref ") != std::string::npos ||
        value.type.find("[ref mut ") != std::string::npos ||
        value.type.find("[ref[") != std::string::npos ||
        value.type.find("[borrow]") != std::string::npos;
}

bool mutBorrowSpelling(const std::string& type) {
    return type.rfind("ref mut ", 0) == 0 ||
        type.rfind("ref mut[", 0) == 0 ||
        type.find("[ref mut ") != std::string::npos ||
        type.find("[ref mut[") != std::string::npos;
}

// A carrier choice type (`Maybe[Span[T]]`, `Maybe[ref Str]`,
// `Maybe[Str]`, `Result[ref T, ArenaError]`): a variant with
// no borrow payload (`None`, `Fail(...)`, `Some("static")`)
// borrows no owner, so its result temp carries static
// provenance instead of no provenance. Without that, a
// payload-less rebind (`c = None`) is indistinguishable from
// an unknown call result and the carrier keeps its previous
// owner in the borrow dataflow.
bool carrierChoiceType(const std::string& type) {
    return type.rfind("Maybe[Span[", 0) == 0 ||
        type.rfind("Maybe[Str]", 0) == 0 ||
        type.find("[ref ") != std::string::npos ||
        type.find("[ref mut ") != std::string::npos ||
        type.find("[ref[") != std::string::npos ||
        type.find("[borrow]") != std::string::npos;
}

bool fnCarrierType(const std::string& type) {
    return type.find("fn(") != std::string::npos;
}

// One input a borrow-carrying call result may borrow when no
// single source is body-proven (the candidate may-set lowering
// stamps, mirroring the frontend multi-candidate guard): a
// ref/ref mut/carrier parameter, a borrow-typed argument value
// (Span/Str/ref/carrier spelling lowering did not stamp), or
// an Fn-typed argument whose captures the callee could hand
// back. An owned/plain input cannot be the source: a safe
// body may only return a borrow of a borrow-typed
// parameter/receiver or a static.
bool candidateBorrowInput(const MirValue& value, MirPlaceKind paramKind) {
    return inheritsBorrow(paramKind) ||
        inheritsBorrow(value.placeKind) ||
        value.useKind == MirUseKind::Borrow ||
        value.useKind == MirUseKind::BorrowMut ||
        borrowTypedValue(value) ||
        value.type.rfind("fn(", 0) == 0 ||
        value.type.rfind("Fn[", 0) == 0 ||
        value.type.find("[fn(") != std::string::npos;
}

// Forced event kind for a value stored into a plain-copy
// destination: a borrow-typed value is read through the
// borrow and copies out (no carrier creation), while an
// owned/plain value keeps its ordinary consume
// classification, so moving an owned plain aggregate into
// the slot still counts as a move.
std::optional<MirEventKind> plainCopyOutKind(
    const MirValue& value, bool plainCopyOut) {
    if (plainCopyOut &&
        (inheritsBorrow(value.placeKind) ||
         value.useKind == MirUseKind::Borrow ||
         value.useKind == MirUseKind::BorrowMut ||
         borrowTypedValue(value))) {
        return MirEventKind::Read;
    }
    return std::nullopt;
}

bool heapStableElementType(const std::string& type) {
    static const char* const prefixes[] = {
        "fn(", "Anchor[", "String", "Vec[", "Queue[",
        "Map[", "Set[", "Arena[",
    };
    for (const char* prefix : prefixes) {
        if (type.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<MirOperandEvent> mirInstEvents(
    const MirInst& inst,
    const MirSignatures& signatures,
    MirUseStats* stats) {
    EventBuilder out;
    out.span = std::visit([](const auto& value) { return value.span; }, inst);

    if (const auto* bind = std::get_if<MirBindingInst>(&inst)) {
        if (bind->init.has_value()) {
            // A plain-copy destination reads through the
            // borrow and copies out: no carrier is created.
            out.value(*bind->init, Context::Consume, MirPlaceKind::Unknown,
                      bind->bindingKey, bind->name,
                      plainCopyOutKind(*bind->init, bind->plainCopyOut));
            for (MirOperandEvent& event : out.events) {
                if (event.kind == MirEventKind::Move) {
                    event.plainDest = bind->bindingKey;
                    event.plainDestFnValue =
                        bind->init->type.rfind("fn(", 0) == 0;
                }
            }
        }
        MirOperandEvent define;
        define.kind = MirEventKind::Define;
        define.key = bind->bindingKey;
        define.name = bind->name;
        define.valueText = bind->init.has_value() ? bind->init->text : bind->name;
        define.placeKind = bind->placeKind;
        define.span = out.span;
        define.initialized = bind->init.has_value();
        define.fnCarrier = fnCarrierType(bind->type) ||
            (bind->init.has_value() && fnCarrierType(bind->init->type));
        define.plainCopyOut = bind->plainCopyOut;
        out.events.push_back(std::move(define));
    } else if (const auto* store = std::get_if<MirStoreInst>(&inst)) {
        if (store->throughBorrow) {
            // A plain pointee slot copies the value out of
            // any borrow behind it (`a = b` swap): a read
            // through that borrow, not a carrier creation.
            out.value(store->value, Context::Consume,
                      MirPlaceKind::Unknown, {}, {},
                      plainCopyOutKind(store->value,
                                       store->plainCopyOut));
            out.simple(MirEventKind::Mutate, store->targetBindingKey,
                       store->target, MirPlaceKind::RefMut);
        } else {
            out.value(store->value, Context::Consume, MirPlaceKind::Unknown,
                      store->targetBindingKey, store->target,
                      plainCopyOutKind(store->value, store->plainCopyOut));
            for (MirOperandEvent& event : out.events) {
                if (event.kind == MirEventKind::Move) {
                    event.plainDest = store->targetBindingKey;
                    event.plainDestFnValue =
                        store->value.type.rfind("fn(", 0) == 0;
                }
            }
            MirOperandEvent define;
            define.kind = MirEventKind::Define;
            define.key = store->targetBindingKey;
            define.name = store->target;
            define.valueText = store->value.text;
            // A rebind of a borrow carrier (`view = identity(ref
            // other)`) redefines a ref/ref mut place: stamp the
            // place kind from the stored value's type so borrow
            // provenance adopts the new source instead of keeping
            // the carrier's first owner.
            define.placeKind = store->plainCopyOut
                ? MirPlaceKind::Plain
                : inheritsBorrow(store->value.placeKind)
                    ? store->value.placeKind
                    : mutBorrowSpelling(store->value.type) &&
                              store->value.type.rfind(
                                  "ref mut", 0) == 0
                        ? MirPlaceKind::RefMut
                        : store->value.type.rfind("ref ", 0) == 0 ||
                                  store->value.type.rfind(
                                      "ref[", 0) == 0 ||
                                  store->value.type == "Str"
                            ? MirPlaceKind::Ref
                            : borrowTypedValue(store->value)
                                ? MirPlaceKind::Carrier
                                : MirPlaceKind::Unknown;
            define.span = out.span;
            define.redefine = true;
            define.fnCarrier = fnCarrierType(store->value.type);
            define.plainCopyOut = store->plainCopyOut;
            out.events.push_back(std::move(define));
        }
    } else if (const auto* store = std::get_if<MirStoreFieldInst>(&inst)) {
        out.value(store->value, Context::Consume, MirPlaceKind::Unknown,
                  {}, {},
                  plainCopyOutKind(store->value, store->plainCopyOut));
        if (!out.events.empty() &&
            out.events.back().kind == MirEventKind::Move &&
            store->object.placeKind != MirPlaceKind::Ref &&
            store->object.placeKind != MirPlaceKind::RefMut) {
            out.events.back().aggregateDest =
                store->object.bindingKey.empty()
                    ? store->object.text
                    : store->object.bindingKey;
            out.events.back().storedElementMove =
                heapStableElementType(store->value.type);
        }
        // View-shape literal fields (`Parser { input: ref[s]
        // source }`): the aggregate value holds each field
        // borrow, so record provenance into the object temp /
        // binding like a choice payload. Storing through a
        // borrow (`tail_node.next = Some(head)` through a
        // ref mut carrier) builds no aggregate here: the value
        // type only spells ref mut because the field place is
        // borrowed, so it records no provenance.
        if (!store->plainCopyOut &&
            (borrowTypedValue(store->value) ||
             fnCarrierType(store->value.type)) &&
            store->object.placeKind != MirPlaceKind::Ref &&
            store->object.placeKind != MirPlaceKind::RefMut) {
            out.provenance(
                store->value,
                store->value.placeKind == MirPlaceKind::RefMut ||
                    store->value.useKind == MirUseKind::BorrowMut ||
                    mutBorrowSpelling(store->value.type),
                store->object.bindingKey,
                store->object.bindingKey.empty() ? store->object.text
                                                  : std::string{},
                false, false, false, false,
                fnCarrierType(store->value.type));
            out.events.back().path = store->field;
        }
        // The object operand is the authorizing place itself
        // (a place-address temp from `index_addr view[1]` for
        // `view[1].s = ...`, a `ref mut` binding, an aggregate
        // temp under construction): reading it is not a second
        // borrow of its root beside the Mutate event below.
        // Classifying the temp's BorrowMut use kind here made
        // the borrow gate report the store as borrowing and
        // changing the same owner in one instruction.
        out.value(store->object, Context::Read, MirPlaceKind::Unknown,
                  {}, {}, MirEventKind::Read);
        // The store itself mutates the object place; when the object
        // is a borrow binding this is mutation through that borrow.
        out.simple(MirEventKind::Mutate, store->object.bindingKey,
                   store->object.text, store->object.placeKind);
        out.events.back().path = store->field;
        if (out.events.back().key.empty() &&
            (!store->object.borrowRootKey.empty() ||
             !store->object.borrowRootName.empty())) {
            MirOperandEvent& mutate = out.events.back();
            mutate.key = store->object.borrowRootKey;
            mutate.name = store->object.borrowRootName;
            mutate.placeKind = store->object.borrowRootKind;
            mutate.path = store->object.borrowPath.empty()
                ? store->field
                : store->object.borrowPath + "." + store->field;
        }
    } else if (const auto* store = std::get_if<MirStoreIndexInst>(&inst)) {
        out.value(store->index, Context::Read);
        out.value(store->value, Context::Consume, MirPlaceKind::Unknown,
                  {}, {},
                  plainCopyOutKind(store->value, store->plainCopyOut));
        if (!out.events.empty() &&
            out.events.back().kind == MirEventKind::Move &&
            store->object.placeKind != MirPlaceKind::Ref &&
            store->object.placeKind != MirPlaceKind::RefMut) {
            out.events.back().aggregateDest =
                store->object.bindingKey.empty()
                    ? store->object.text
                    : store->object.bindingKey;
            out.events.back().storedElementMove =
                heapStableElementType(store->value.type);
        }
        // Storing a closure/carrier element joins its
        // provenance into the container place, like a field
        // store, so extracting it later chains to its
        // capture sources.
        if (!store->plainCopyOut &&
            (borrowTypedValue(store->value) ||
             fnCarrierType(store->value.type)) &&
            store->object.placeKind != MirPlaceKind::Ref &&
            store->object.placeKind != MirPlaceKind::RefMut) {
            out.provenance(
                store->value,
                store->value.placeKind == MirPlaceKind::RefMut ||
                    store->value.useKind == MirUseKind::BorrowMut ||
                    mutBorrowSpelling(store->value.type),
                store->object.bindingKey,
                store->object.bindingKey.empty() ? store->object.text
                                                  : std::string{},
                false, false, false, false,
                fnCarrierType(store->value.type));
            out.events.back().path = "*";
        }
        // Same authorizing-place read as the field store above.
        out.value(store->object, Context::Read, MirPlaceKind::Unknown,
                  {}, {}, MirEventKind::Read);
        out.simple(MirEventKind::Mutate, store->object.bindingKey,
                   store->object.text, store->object.placeKind);
        out.events.back().path = "*";
        if (out.events.back().key.empty() &&
            (!store->object.borrowRootKey.empty() ||
             !store->object.borrowRootName.empty())) {
            MirOperandEvent& mutate = out.events.back();
            mutate.key = store->object.borrowRootKey;
            mutate.name = store->object.borrowRootName;
            mutate.placeKind = store->object.borrowRootKind;
            mutate.path = store->object.borrowPath.empty()
                ? std::string("*")
                : store->object.borrowPath + ".*";
        }
    } else if (const auto* ret = std::get_if<MirReturnInst>(&inst)) {
        out.value(ret->value, Context::Consume, MirPlaceKind::Unknown,
                  {}, {},
                  plainCopyOutKind(ret->value, ret->plainCopyOut));
    } else if (const auto* discard = std::get_if<MirDiscardInst>(&inst)) {
        out.value(discard->value, Context::Read);
    } else if (const auto* drop = std::get_if<MirDropInst>(&inst)) {
        out.simple(MirEventKind::Drop, drop->bindingKey, drop->name);
        out.events.back().consumedDrop = drop->afterConsume;
    } else if (std::get_if<MirDropFlagInst>(&inst)) {
        // Hidden drop-flag store: not a use of the value.
    } else if (const auto* branch = std::get_if<MirBranchInst>(&inst)) {
        out.value(branch->condition, Context::Read);
    } else if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
        if (scan->borrowsIterable) {
            // Shared borrow of the iterable owner for the whole
            // body; the item binding carries it, so owner
            // mutation/move/drop while the item is still used is
            // a borrow conflict (the AST scan token, at liveness
            // precision). The header repeats per iteration; the
            // creation event is exempt from conflicting with the
            // item borrow it re-creates. A literal/temporary
            // iterable without a named root still creates the
            // borrow: the item roots at the temporary slot (or
            // the projection root behind it, which value()
            // stamps from borrowRootKey/Name/Path), so it is
            // tracked and an item assigned out of the scan is a
            // temporary escape, not silently rooted at itself.
            if (stats) {
                ++stats->scanBorrows;
            }
            const size_t borrowIndex = out.events.size();
            out.value(scan->iterable, Context::Read,
                      MirPlaceKind::Unknown, scan->itemBindingKey,
                      scan->itemName, MirEventKind::Borrow);
            if (scan->iterable.bindingKey.empty() &&
                !scan->iterableRootKey.empty()) {
                MirOperandEvent& borrow = out.events[borrowIndex];
                borrow.key = scan->iterableRootKey;
                borrow.name = scan->iterableRootName;
                borrow.valueText = scan->iterableRootName;
                borrow.path = scan->iterablePath;
            }
            out.events[borrowIndex].scopedCarrier = true;
        } else {
            out.value(scan->iterable, Context::Read);
        }
    } else if (const auto* scan = std::get_if<MirScanInitInst>(&inst)) {
        out.value(scan->iterable, Context::Read);
    } else if (const auto* pick = std::get_if<MirPickInst>(&inst)) {
        if (pick->consumesScrutinee) {
            if (stats && !pick->value.bindingKey.empty() &&
                pick->value.placeKind == MirPlaceKind::Owned) {
                ++stats->scrutineeConsumes;
            }
            out.value(pick->value, Context::Consume);
        } else {
            out.value(pick->value, Context::Read);
        }
        // Token inheritance: a ref/carrier payload binding holds
        // the scrutinee's borrow (Maybe[ref Str], Arena try_get
        // Ok(ref T)); an owned payload owns its data instead.
        for (const MirPickCase& pickCase : pick->cases) {
            for (size_t i = 0; i < pickCase.bindings.size(); ++i) {
                const MirPlaceKind kind =
                    i < pickCase.bindingPlaceKinds.size()
                        ? pickCase.bindingPlaceKinds[i]
                        : MirPlaceKind::Unknown;
                if (!inheritsBorrow(kind)) {
                    continue;
                }
                const std::string key =
                    i < pickCase.bindingKeys.size()
                        ? pickCase.bindingKeys[i]
                        : std::string{};
                out.provenance(
                    pick->value, kind == MirPlaceKind::RefMut, key,
                    key.empty() ? pickCase.bindings[i] : std::string{},
                    /*scopedCarrier=*/true, false, false, false,
                    fnCarrierType(pick->value.type));
            }
        }
    } else if (const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
        if (tryInst->consumesScrutinee) {
            if (stats && !tryInst->value.bindingKey.empty() &&
                tryInst->value.placeKind == MirPlaceKind::Owned) {
                ++stats->scrutineeConsumes;
            }
            out.value(tryInst->value, Context::Consume);
        } else {
            out.value(tryInst->value, Context::Read);
        }
        if (inheritsBorrow(tryInst->okPlaceKind)) {
            out.provenance(
                tryInst->value,
                tryInst->okPlaceKind == MirPlaceKind::RefMut,
                tryInst->okBindingKey,
                tryInst->okBindingKey.empty() ? tryInst->okName
                                               : std::string{},
                /*scopedCarrier=*/true, false, false, false,
                fnCarrierType(tryInst->value.type));
        }
        if (inheritsBorrow(tryInst->failPlaceKind)) {
            out.provenance(
                tryInst->value,
                tryInst->failPlaceKind == MirPlaceKind::RefMut,
                tryInst->failBindingKey,
                tryInst->failBindingKey.empty() ? tryInst->failName
                                                 : std::string{},
                /*scopedCarrier=*/true, false, false, false,
                fnCarrierType(tryInst->value.type));
        }
    } else if (const auto* choice = std::get_if<MirChoiceMakeInst>(&inst)) {
        for (size_t i = 0; i < choice->payloads.size(); ++i) {
            const bool plainPayload =
                i < choice->payloadPlainCopyOut.size() &&
                choice->payloadPlainCopyOut[i];
            out.value(choice->payloads[i], Context::Consume,
                      MirPlaceKind::Unknown, {}, {},
                      plainCopyOutKind(choice->payloads[i], plainPayload));
            if (!out.events.empty() &&
                out.events.back().kind ==
                    MirEventKind::Move) {
                out.events.back().aggregateDest =
                    choice->result;
                out.events.back().storedElementMove =
                    heapStableElementType(
                        choice->payloads[i].type);
            }
        }
        // Some(view) / Ok(ref x): the carrier result holds the
        // payload's borrow. Several borrow payloads would need
        // several roots; record each and let the borrow check
        // union them. A carrier variant with no borrow payload
        // (`None`, `Fail(...)`, `Some("static")` when the static
        // payload is not itself stamped as a borrow) borrows no
        // owner: record static provenance so a payload-less
        // rebind kills the carrier's previous provenance in the
        // borrow dataflow instead of looking unknown.
        bool anyBorrowPayload = false;
        for (size_t i = 0; i < choice->payloads.size(); ++i) {
            const MirValue& payload = choice->payloads[i];
            const bool plainPayload =
                i < choice->payloadPlainCopyOut.size() &&
                choice->payloadPlainCopyOut[i];
            if (!plainPayload &&
                (borrowTypedValue(payload) ||
                 fnCarrierType(payload.type))) {
                anyBorrowPayload = true;
                out.provenance(
                    payload,
                    payload.placeKind == MirPlaceKind::RefMut ||
                        payload.useKind == MirUseKind::BorrowMut ||
                        mutBorrowSpelling(payload.type),
                    std::string{}, choice->result);
            }
        }
        if (!anyBorrowPayload &&
            (choice->borrowCarrierResult ||
             carrierChoiceType(choice->type) ||
             fnCarrierType(choice->type))) {
            MirValue staticSource;
            staticSource.text = "\"\"";
            out.provenance(
                staticSource, false, std::string{}, choice->result);
        }
    } else if (const auto* call = std::get_if<MirCallInst>(&inst)) {
        if (call->builtinReceiver.has_value()) {
            const MirValue& receiver = *call->builtinReceiver;
            // Vec push/try_push/pop mutate the receiver place and may
            // reallocate its buffer, so the borrow analysis must see a
            // mutation, not only a borrow: a live Span carrier over the
            // same owner conflicts with it. The mutation event alone
            // carries that conflict (a BorrowMut beside it would
            // conflict with itself inside the call).
            const std::string tag = call->builtinTag.value_or("");
            const bool capacityFamily =
                tag == "Vec.clear" || tag == "Vec.truncate" ||
                tag == "Vec.reserve" || tag == "Vec.try_reserve" ||
                tag == "Vec.shrink_to_fit" ||
                tag == "Set.clear" || tag == "Set.reserve" ||
                tag == "Set.try_reserve" || tag == "Set.shrink_to_fit" ||
                tag == "Map.clear" || tag == "Map.reserve" ||
                tag == "Map.try_reserve" || tag == "Map.shrink_to_fit" ||
                tag == "Queue.clear" || tag == "Queue.truncate" ||
                tag == "Queue.reserve" || tag == "Queue.try_reserve" ||
                tag == "Queue.shrink_to_fit";
            const bool mutatingReceiver = tag == "Vec.push" ||
                tag == "Vec.try_push" || tag == "Vec.pop" ||
                tag == "Set.insert" || tag == "Set.remove" ||
                tag == "Map.insert" || tag == "Map.remove" ||
                tag == "Queue.push" || tag == "Queue.try_push" ||
                tag == "Queue.pop" || capacityFamily;
            if (mutatingReceiver) {
                out.value(receiver, Context::Read);
                out.simple(MirEventKind::Mutate, receiver.bindingKey,
                           receiver.text, receiver.placeKind);
                // reserve/try_reserve/shrink_to_fit may
                // reallocate like growth; clear/truncate only
                // drop elements and publish the new length.
                const std::string capacityMethod =
                    tag.substr(tag.find('.') + 1);
                out.events.back().growthMutate =
                    tag == "Vec.push" ||
                    tag == "Vec.try_push" ||
                    tag == "Queue.push" ||
                    tag == "Queue.try_push" ||
                    (capacityFamily &&
                     (capacityMethod == "reserve" ||
                      capacityMethod == "try_reserve" ||
                      capacityMethod == "shrink_to_fit"));
                out.events.back()
                    .keepingExtractionMutate =
                    call->keepingExtraction;
            } else {
                if (stats &&
                    call->receiverParamKind == MirPlaceKind::Unknown &&
                    !receiver.bindingKey.empty() &&
                    receiver.placeKind == MirPlaceKind::Owned &&
                    receiver.useKind == MirUseKind::Unknown) {
                    ++stats->untrackedReceivers;
                }
                out.value(receiver, Context::CallArg,
                          call->receiverParamKind);
                if (!out.events.empty()) {
                    out.events.back().growthMutate =
                        tag == "Arena.alloc" ||
                        tag == "Arena.try_alloc" ||
                        tag == "Pool.alloc" ||
                        tag == "Pool.try_alloc";
                }
            }
        }
        const MirFunction* callee = nullptr;
        if (!call->calleeSymbol.empty()) {
            const auto found = signatures.bySymbol.find(call->calleeSymbol);
            if (found != signatures.bySymbol.end()) {
                callee = found->second;
            }
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const MirValue& arg = call->args[i];
            // The lowering stamp is the signature truth for every
            // callee kind; the resolved MirFunction is the fallback
            // for calls lowering did not stamp.
            MirPlaceKind paramKind = MirPlaceKind::Unknown;
            if (i < call->argParamKinds.size()) {
                paramKind = call->argParamKinds[i];
            } else if (callee && i < callee->params.size()) {
                paramKind = callee->params[i].placeKind;
            }
            if (stats && paramKind == MirPlaceKind::Unknown &&
                !arg.bindingKey.empty() &&
                arg.placeKind == MirPlaceKind::Owned &&
                arg.useKind == MirUseKind::Unknown) {
                ++stats->untrackedCallArgs;
            }
            const size_t argEventIndex = out.events.size();
            out.value(arg, Context::CallArg, paramKind);
            const std::string tag =
                call->builtinTag.value_or("");
            // `Map.insert`/`replace` store only their
            // value argument (index 1); the key/index
            // argument is not a stored element (a
            // duplicate key drops the incoming key).
            const bool storingBuiltin =
                tag == "Vec.push" ||
                tag == "Vec.try_push" ||
                tag == "Queue.push" ||
                tag == "Queue.try_push" ||
                tag == "Arena.alloc" ||
                tag == "Arena.try_alloc" ||
                tag == "Pool.alloc" ||
                tag == "Pool.try_alloc" ||
                tag == "Anchor.new" ||
                tag == "Vec.literal" ||
                ((tag == "Map.insert" ||
                  tag == "Vec.replace" ||
                  tag == "Array.replace") &&
                 i == 1);
            if (storingBuiltin && !out.events.empty() &&
                out.events.back().kind ==
                    MirEventKind::Move &&
                heapStableElementType(arg.type)) {
                out.events.back().storedElementMove = true;
                if (call->builtinReceiver.has_value() &&
                    tag != "Anchor.new" &&
                    tag != "Vec.literal") {
                    out.events.back().aggregateDest =
                        call->builtinReceiver
                                ->bindingKey.empty()
                            ? call->builtinReceiver->text
                            : call->builtinReceiver
                                  ->bindingKey;
                } else if (call->result.has_value()) {
                    out.events.back().aggregateDest =
                        *call->result;
                }
            }
            // Bound-result store value argument: stamp
            // the receiver even when an aggregate wraps
            // the guarded element (`bags.replace(0,
            // Bag { fs: vec[m] })`), so the conflict
            // scan can tell this store from a later
            // store over the same receiver.
            const bool boundStoreArg =
                ((tag == "Map.insert" ||
                  tag == "Vec.replace" ||
                  tag == "Array.replace") &&
                 i == 1) ||
                ((tag == "Vec.try_push" ||
                  tag == "Queue.try_push") &&
                 i == 0);
            // The aggregate argument event may classify
            // as a read (no owned param stamp), so stamp
            // the argument event itself, not only a move.
            if (boundStoreArg &&
                argEventIndex < out.events.size() &&
                call->builtinReceiver.has_value() &&
                !call->builtinReceiver->bindingKey
                     .empty()) {
                out.events[argEventIndex].boundStoreDest =
                    call->builtinReceiver->bindingKey;
            }
            // Proven helper store / extraction
            // (integrasi60 residual): the source
            // argument move is a stored-element move
            // into the target place exactly as a
            // builtin storing method's argument; a
            // growth/try_push target borrow drops no
            // stored element; an insert/replace
            // target borrow is that store's own
            // receiver mutation; an extraction
            // target borrow keeps the extracted
            // element intact in the keeping place.
            // The may-store storeEffects summary alone
            // stamps none of this: only the ownership
            // must-store proof does.
            // A proven non-dropping helper input
            // (integrasi62 residual): that argument
            // borrow destroys no stored element,
            // exactly as a growth store's receiver.
            for (const size_t noDrop :
                 call->provenHelperNoDropInputs) {
                if (i == noDrop &&
                    argEventIndex < out.events.size()) {
                    out.events[argEventIndex]
                        .growthMutate = true;
                }
            }
            for (const auto& proven :
                 call->provenHelperStores) {
                if (argEventIndex >= out.events.size()) {
                    break;
                }
                MirOperandEvent& event =
                    out.events[argEventIndex];
                if (proven.extraction) {
                    if (i == proven.target) {
                        event.keepingExtractionMutate =
                            true;
                    }
                    continue;
                }
                if (i == proven.source &&
                    event.kind == MirEventKind::Move &&
                    heapStableElementType(arg.type)) {
                    event.storedElementMove = true;
                    if (proven.target <
                        call->args.size()) {
                        const MirValue& target =
                            call->args[proven.target];
                        event.aggregateDest =
                            target.bindingKey.empty()
                                ? target.text
                                : target.bindingKey;
                    }
                }
                if (i == proven.source &&
                    proven.handBackOld &&
                    proven.target < call->args.size() &&
                    !call->args[proven.target]
                         .bindingKey.empty()) {
                    event.boundStoreDest =
                        call->args[proven.target]
                            .bindingKey;
                }
                if (i == proven.target) {
                    if (proven.handBackOld) {
                        // That store's own receiver
                        // mutation: the old element
                        // lands in the keeping place
                        // the frontend guard clones
                        // to, exactly as a keeping
                        // extraction.
                        event.keepingExtractionMutate =
                            true;
                    } else {
                        event.growthMutate = true;
                    }
                }
            }
        }
        if (call->result.has_value() &&
            (call->borrowSourceArg.has_value() || call->borrowFromReceiver)) {
            // One provenance source per may-set input: the
            // receiver (builtinReceiver, or args[0] for a
            // user method) plus every stamped source
            // argument. A multi-source return records all
            // of them, so mutating any named owner while
            // the result is live is a definite conflict and
            // mutating a non-source stays legal.
            const bool mut =
                call->type.find("ref mut") != std::string::npos;
            const auto emitProvenance =
                [&](const MirValue& source,
                    const std::vector<std::string>& paths) {
                    if (paths.empty()) {
                        out.provenance(source, mut, std::string{},
                                       *call->result);
                        return;
                    }
                    for (const std::string& path : paths) {
                        out.provenance(
                            source, mut, std::string{},
                            *call->result, false, false, false,
                            false, false, path);
                    }
                };
            if (call->borrowFromReceiver &&
                call->builtinReceiver.has_value()) {
                emitProvenance(*call->builtinReceiver,
                               call->borrowReceiverPaths);
            } else if (call->borrowFromReceiver &&
                       !call->args.empty()) {
                emitProvenance(call->args.front(),
                               call->borrowReceiverPaths);
            }
            std::vector<size_t> sourceArgs = call->borrowSourceArgs;
            if (sourceArgs.empty() &&
                call->borrowSourceArg.has_value()) {
                sourceArgs.push_back(*call->borrowSourceArg);
            }
            for (const size_t sourceIndex : sourceArgs) {
                if (sourceIndex < call->args.size()) {
                    const auto paths =
                        call->borrowSourcePaths.find(sourceIndex);
                    emitProvenance(
                        call->args[sourceIndex],
                        paths == call->borrowSourcePaths.end()
                            ? std::vector<std::string>{}
                            : paths->second);
                }
            }
        }
        if (call->result.has_value() && call->borrowFromClosureInputs) {
            // The fn type does not say whether the returned
            // borrow came from a capture or from an argument,
            // so the result may borrow either: one provenance
            // source for the closure receiver (its captures,
            // followed through the closure binding) and one per
            // borrow-typed argument. An owned/plain argument
            // cannot be the source of a returned borrow.
            const bool mut =
                call->type.find("ref mut") != std::string::npos;
            if (call->builtinReceiver.has_value()) {
                out.provenance(
                    *call->builtinReceiver, mut, std::string{},
                    *call->result);
                // The returned view may point into the closure
                // environment itself (a move capture of owned
                // storage returned as `text.as_str()`), so the
                // receiver place is a root beside its captures:
                // dropping/rebinding that place while the result
                // is live destroys the environment. The borrow
                // check suppresses this root when the receiver
                // creation proves no owned environment (borrow,
                // static, plain, or carrier-only captures), so
                // rebinding those slots stays legal.
                out.provenance(
                    *call->builtinReceiver, mut, std::string{},
                    *call->result, false, /*rootPlace=*/true);
            }
            for (size_t i = 0; i < call->args.size(); ++i) {
                const MirPlaceKind paramKind =
                    i < call->argParamKinds.size()
                        ? call->argParamKinds[i]
                        : MirPlaceKind::Unknown;
                if (candidateBorrowInput(call->args[i], paramKind)) {
                    out.provenance(
                        call->args[i], mut, std::string{},
                        *call->result);
                }
            }
        }
        if (call->result.has_value() && call->borrowEnvResult) {
            // Builtin element move-out: the closure environment
            // leaves the container with the result temp.
            MirValue envSource;
            envSource.text = *call->result;
            envSource.type = call->type;
            out.provenance(
                envSource, false, std::string{}, *call->result,
                false, false, /*envOwned=*/true);
        }
        if (call->result.has_value() &&
            call->borrowFromCandidateInputs) {
            // No single source is body-proven (contract or
            // generic-bound method, unproven export summary, a
            // derived source the body did not prove): the result
            // may borrow any borrow-typed input -- the receiver
            // when it is borrow-typed (a generic-bound receiver
            // rides in builtinReceiver, a user method's in
            // args[0]) and each borrow/Fn-typed argument -- and
            // no owner outside that set. Recording the may-set
            // replaces a rebound carrier's previous provenance
            // with exactly these roots; recording nothing left
            // the result unknown and kept the previous owner
            // bound forever. With no candidate input at all the
            // may-set is empty: a safe body may only return a
            // borrow of a borrow-typed input or a static/None
            // (returning a view of an owned receiver/parameter
            // or of a stored borrow is rejected CAT0114, and
            // aggregates/collections cannot store a borrow), so
            // the result borrows no local owner and records
            // static provenance instead of staying unknown --
            // `make[Maybe[Span[T]]]()` over a `T: Default`
            // bound is the reachable shape. An exact derived
            // source beside the stamp already recorded its root
            // above, so the static record is only for the
            // genuinely input-less result.
            const bool mut =
                call->type.find("ref mut") != std::string::npos;
            bool recordedCandidate = false;
            if (call->builtinReceiver.has_value() &&
                candidateBorrowInput(*call->builtinReceiver,
                                     call->receiverParamKind)) {
                recordedCandidate = true;
                out.provenance(
                    *call->builtinReceiver, mut, std::string{},
                    *call->result);
            }
            for (size_t i = 0; i < call->args.size(); ++i) {
                const MirPlaceKind paramKind =
                    i < call->argParamKinds.size()
                        ? call->argParamKinds[i]
                        : MirPlaceKind::Unknown;
                if (candidateBorrowInput(call->args[i], paramKind)) {
                    recordedCandidate = true;
                    out.provenance(
                        call->args[i], mut, std::string{},
                        *call->result);
                }
            }
            if (!recordedCandidate &&
                !call->borrowSourceArg.has_value() &&
                !call->borrowFromReceiver &&
                !call->borrowStaticResult) {
                MirValue staticSource;
                staticSource.text = "\"\"";
                out.provenance(
                    staticSource, false, std::string{},
                    *call->result);
            }
        }
        if (call->result.has_value() && call->borrowStaticResult) {
            // Every return of the callee is static text: the
            // result borrows no owner.
            MirValue staticSource;
            staticSource.text = "\"\"";
            out.provenance(
                staticSource, false, std::string{}, *call->result);
        }
        if (call->result.has_value() && call->builtinTag.has_value() &&
            (*call->builtinTag == "Closure.create" ||
             *call->builtinTag == "Closure.create_move")) {
            // A borrow-capture closure holds a shared borrow of
            // every capture for as long as the closure value is
            // used; record one provenance source per capture.
            // A move-capture closure owns copies of its captures
            // in its environment, so consuming it does not move
            // the captured owners: only a capture that is itself
            // a borrow carrier (a Span/ref/view value moved into
            // the environment) still borrows its owner through
            // the closure. With no borrowed capture the result
            // borrows no owner and records static provenance, so
            // rebinding a slot from a borrow literal to a move
            // literal kills the slot's previous capture root
            // instead of keeping it bound to the old literal.
            const bool moveCapture =
                *call->builtinTag == "Closure.create_move";
            // A move capture of owned storage (String, Vec, a
            // shape, a nested closure) lives in the closure
            // environment: a returned view may point into it,
            // so the environment itself is a provenance root
            // that transfers to the adopting Fn binding. Plain,
            // carrier, and borrow captures hold no such storage
            // (their roots, recorded below, are the owners), so
            // that creation proves no owned environment and a
            // call result does not root at the closure slot.
            const bool envOwnedCapture = moveCapture &&
                [&] {
                    for (const MirValue& capture : call->args) {
                        if (capture.placeKind ==
                                MirPlaceKind::Owned &&
                            !borrowTypedValue(capture)) {
                            return true;
                        }
                    }
                    return false;
                }();
            bool recorded = false;
            for (const MirValue& capture : call->args) {
                if (moveCapture && !borrowTypedValue(capture)) {
                    continue;
                }
                recorded = true;
                out.provenance(
                    capture,
                    capture.placeKind == MirPlaceKind::RefMut ||
                        capture.useKind == MirUseKind::BorrowMut,
                    std::string{}, *call->result, false, false,
                    false, /*provenNoEnv=*/!envOwnedCapture);
            }
            if (envOwnedCapture) {
                MirValue envSource;
                envSource.text = *call->result;
                envSource.type = call->type;
                out.provenance(
                    envSource, false, std::string{}, *call->result,
                    false, false, /*envOwned=*/true);
                recorded = true;
            }
            if (!recorded) {
                MirValue staticSource;
                staticSource.text = "\"\"";
                out.provenance(
                    staticSource, false, std::string{}, *call->result,
                    false, false, false, /*provenNoEnv=*/true);
            }
        }
        if (call->result.has_value() && call->builtinTag.has_value() &&
            (*call->builtinTag == "Default.default" ||
             *call->builtinTag == "Vec.default" ||
             *call->builtinTag == "Map.default" ||
             *call->builtinTag == "Set.default" ||
             *call->builtinTag == "Queue.default")) {
            // Str.default() is the static empty view and a
            // carrier Maybe's default is None: no owner. The
            // orphan rule keeps a user Default impl off
            // Maybe[Span[T]]/Maybe[Str]/Maybe[ref T], so this
            // tag on a carrier type is always the builtin None,
            // never a hand-written default that could hand back
            // a borrow. Without the record the result looked
            // unknown and a rebound carrier kept its previous
            // owner forever. An Fn-carrying default is the same
            // shape (`Maybe[fn() -> Int32].default()` is None,
            // an empty Vec/Map/Set/Queue holds no closure), and
            // a derived Default holds only field defaults,
            // never a caller local. The record is not gated on
            // the type spelling: a shape element carrying a
            // closure (`Map[Int32, Bag].default()`) spells no
            // `fn(`, and without the static record a fresh
            // container defined in a loop kept the previous
            // iteration's element roots through the back edge.
            MirValue staticSource;
            staticSource.text = "\"\"";
            out.provenance(
                staticSource, false, std::string{}, *call->result);
        }
        if (call->result.has_value() && call->builtinTag.has_value() &&
            (*call->builtinTag == "Vec.literal" ||
             *call->builtinTag == "Map.literal" ||
             *call->builtinTag == "Set.literal")) {
            // A container literal carries exactly the
            // provenance of its elements: an empty literal (or
            // one holding only owned/plain elements) borrows
            // no owner and records static provenance, so
            // storing it into a field/binding is not a
            // temporary-borrow escape; a closure element that
            // captured a parameter source chains that source
            // into the container place. Not gated on the type
            // spelling either: an aggregate element temp
            // (`vec[Bag { fs: vec[m] }]`) spells no `fn(` at
            // the container type, so its temp provenance
            // chains here, and a fresh literal defined in a
            // loop replaces the previous iteration's roots
            // instead of unioning them through the back edge.
            bool recorded = false;
            const bool carrierContainer =
                carrierChoiceType(call->type) ||
                fnCarrierType(call->type) ||
                borrowTypedValue(MirValue{"", call->type});
            for (const MirValue& element : call->args) {
                const bool tempElement =
                    element.bindingKey.empty() &&
                    element.text.size() > 1 &&
                    element.text.front() == '%' &&
                    element.text[1] == 't';
                // A borrow element into a plain container
                // copies out (`vec[rp]` of a plain shape):
                // the container owns the copy and borrows
                // no owner, so only a carrier container
                // chains a borrow element's provenance.
                if (!fnCarrierType(element.type) &&
                    !tempElement &&
                    !(borrowTypedValue(element) &&
                      carrierContainer)) {
                    continue;
                }
                recorded = true;
                out.provenance(
                    element,
                    element.placeKind == MirPlaceKind::RefMut ||
                        element.useKind == MirUseKind::BorrowMut ||
                        mutBorrowSpelling(element.type),
                    std::string{}, *call->result, false, false,
                    false, false,
                    fnCarrierType(element.type) ||
                        tempElement);
            }
            if (!recorded) {
                MirValue staticSource;
                staticSource.text = "\"\"";
                out.provenance(
                    staticSource, false, std::string{},
                    *call->result);
            }
        }
        // Implicit fn provenance store effects: provenance
        // flows from each source input into the target
        // place, so the target container guards the source
        // owners while it lives. Input 0 is the builtin
        // receiver when present, then the arguments.
        for (const auto& effect : call->storeEffects) {
            const auto inputValue =
                [&](size_t index) -> const MirValue* {
                if (call->builtinReceiver.has_value()) {
                    if (index == 0) {
                        return &*call->builtinReceiver;
                    }
                    --index;
                }
                return index < call->args.size()
                    ? &call->args[index]
                    : nullptr;
            };
            const MirValue* target = inputValue(effect.target);
            if (!target) {
                continue;
            }
            for (const size_t sourceIndex : effect.sources) {
                const MirValue* source = inputValue(sourceIndex);
                if (!source) {
                    continue;
                }
                out.provenance(
                    *source,
                    source->placeKind == MirPlaceKind::RefMut ||
                        source->useKind == MirUseKind::BorrowMut ||
                        mutBorrowSpelling(source->type),
                    target->bindingKey,
                    target->bindingKey.empty() ? target->text
                                                : std::string{},
                    false, false, false, false,
                    /*fnCarrier=*/true);
            }
            for (const std::string& claim : effect.staticClaims) {
                MirValue claimSource;
                claimSource.text = claim;
                claimSource.bindingKey = "static:" + claim;
                claimSource.placeKind = MirPlaceKind::RefMut;
                out.provenance(
                    claimSource, true, target->bindingKey,
                    target->bindingKey.empty() ? target->text
                                                : std::string{},
                    false, false, false, false,
                    /*fnCarrier=*/true);
            }
        }
    } else if (const auto* field = std::get_if<MirFieldInst>(&inst)) {
        const bool refResult = field->type.rfind("ref mut ", 0) == 0 ||
            field->type.rfind("ref ", 0) == 0 ||
            field->type.rfind("ref[", 0) == 0 ||
            field->type.rfind("ref mut[", 0) == 0;
        if (field->address || field->borrowResult || refResult) {
            // Place-address projection, a ref-typed field load,
            // or a borrow-carrying field value (a scoped
            // `ref[s] Str` view-shape field, a carrier field):
            // creates a borrow of the object place's field into
            // the result temp (provenance for the binding that
            // adopts the temp, at field-path precision). An
            // object temp chains through its own creation
            // provenance, so extracting a view field from a
            // temporary view aggregate roots at the aggregate's
            // sources, not at the temporary slot.
            MirOperandEvent event;
            event.kind = mutBorrowSpelling(field->type)
                ? MirEventKind::BorrowMut
                : MirEventKind::Borrow;
            event.key = field->object.bindingKey;
            event.name = field->object.text;
            event.valueText = field->object.text;
            event.placeKind = field->object.placeKind;
            event.span = out.span;
            event.createsName = field->result;
            event.path = field->field;
            // Extracting a closure from an owned aggregate is
            // not a borrow of the aggregate slot: the element
            // carries implicit provenance chained through the
            // object's creation (a temporary container's
            // sources, not the moved argument that filled
            // it), so the event is provenance-only. A
            // borrow-carrier field keeps the borrow event and
            // its root override below.
            const bool fnCarrierResult =
                !field->address && !refResult &&
                event.key.empty() &&
                fnCarrierType(field->type) &&
                !borrowTypedValue(MirValue{"", field->type});
            event.provenanceOnly = fnCarrierResult;
            event.fnCarrier = fnCarrierResult;
            if (!fnCarrierResult && event.key.empty() &&
                (!field->object.borrowRootKey.empty() ||
                 !field->object.borrowRootName.empty())) {
                event.key = field->object.borrowRootKey;
                event.name = field->object.borrowRootName;
                event.placeKind = field->object.borrowRootKind;
                event.path = field->object.borrowPath.empty()
                    ? field->field
                    : field->object.borrowPath + "." + field->field;
            }
            out.events.push_back(std::move(event));
            for (const MirTemporaryDrop& owner :
                 field->object.borrowedOwners) {
                MirOperandEvent drop;
                drop.kind = MirEventKind::Drop;
                drop.key = owner.bindingKey;
                drop.name = owner.name;
                drop.valueText = owner.name;
                drop.span = out.span;
                out.events.push_back(std::move(drop));
            }
        } else {
            out.value(field->object, Context::Read);
        }
    } else if (const auto* index = std::get_if<MirIndexInst>(&inst)) {
        out.value(index->index, Context::Read);
        const bool refResult = index->type.rfind("ref mut ", 0) == 0 ||
            index->type.rfind("ref ", 0) == 0 ||
            index->type.rfind("ref[", 0) == 0 ||
            index->type.rfind("ref mut[", 0) == 0;
        if (index->address || index->borrowResult || refResult) {
            MirOperandEvent event;
            event.kind = mutBorrowSpelling(index->type)
                ? MirEventKind::BorrowMut
                : MirEventKind::Borrow;
            event.key = index->object.bindingKey;
            event.name = index->object.text;
            event.valueText = index->object.text;
            event.placeKind = index->object.placeKind;
            event.span = out.span;
            event.createsName = index->result;
            event.path = "*";
            // Same implicit-provenance extraction as the
            // field form above: a closure element chains
            // through the container's creation provenance,
            // never a borrow of a moved source slot.
            const bool fnCarrierResult =
                !index->address && !refResult &&
                event.key.empty() &&
                fnCarrierType(index->type) &&
                !borrowTypedValue(MirValue{"", index->type});
            event.provenanceOnly = fnCarrierResult;
            event.fnCarrier = fnCarrierResult;
            if (!fnCarrierResult && event.key.empty() &&
                (!index->object.borrowRootKey.empty() ||
                 !index->object.borrowRootName.empty())) {
                event.key = index->object.borrowRootKey;
                event.name = index->object.borrowRootName;
                event.placeKind = index->object.borrowRootKind;
                event.path = index->object.borrowPath.empty()
                    ? std::string("*")
                    : index->object.borrowPath + ".*";
            }
            out.events.push_back(std::move(event));
            for (const MirTemporaryDrop& owner :
                 index->object.borrowedOwners) {
                MirOperandEvent drop;
                drop.kind = MirEventKind::Drop;
                drop.key = owner.bindingKey;
                drop.name = owner.name;
                drop.valueText = owner.name;
                drop.span = out.span;
                out.events.push_back(std::move(drop));
            }
        } else {
            out.value(index->object, Context::Read);
        }
    } else if (const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
        out.value(unary->operand, Context::Read);
    } else if (const auto* binary = std::get_if<MirBinaryInst>(&inst)) {
        out.value(binary->left, Context::Read);
        out.value(binary->right, Context::Read);
    }
    // Goto/stop/skip carry no operands.
    return out.events;
}

} // namespace claw::frontend::mir_analysis
