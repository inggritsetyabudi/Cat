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
        event.span = span;
        if (event.kind == MirEventKind::Borrow ||
            event.kind == MirEventKind::BorrowMut) {
            event.createsKey = createsKey;
            event.createsName = createsName;
            if (event.key.empty() && !operand.borrowRootKey.empty()) {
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
};

} // namespace

std::vector<MirOperandEvent> mirInstEvents(
    const MirInst& inst,
    const MirSignatures& signatures,
    MirUseStats* stats) {
    EventBuilder out;
    out.span = std::visit([](const auto& value) { return value.span; }, inst);

    if (const auto* bind = std::get_if<MirBindingInst>(&inst)) {
        if (bind->init.has_value()) {
            out.value(*bind->init, Context::Consume, MirPlaceKind::Unknown,
                      bind->bindingKey, bind->name);
        }
        MirOperandEvent define;
        define.kind = MirEventKind::Define;
        define.key = bind->bindingKey;
        define.name = bind->name;
        define.valueText = bind->init.has_value() ? bind->init->text : bind->name;
        define.placeKind = bind->placeKind;
        define.span = out.span;
        define.initialized = bind->init.has_value();
        out.events.push_back(std::move(define));
    } else if (const auto* store = std::get_if<MirStoreInst>(&inst)) {
        if (store->throughBorrow) {
            out.value(store->value, Context::Consume);
            out.simple(MirEventKind::Mutate, store->targetBindingKey,
                       store->target, MirPlaceKind::RefMut);
        } else {
            out.value(store->value, Context::Consume, MirPlaceKind::Unknown,
                      store->targetBindingKey, store->target);
            MirOperandEvent define;
            define.kind = MirEventKind::Define;
            define.key = store->targetBindingKey;
            define.name = store->target;
            define.valueText = store->value.text;
            define.span = out.span;
            define.redefine = true;
            out.events.push_back(std::move(define));
        }
    } else if (const auto* store = std::get_if<MirStoreFieldInst>(&inst)) {
        out.value(store->value, Context::Consume);
        out.value(store->object, Context::Read);
        // The store itself mutates the object place; when the object
        // is a borrow binding this is mutation through that borrow.
        out.simple(MirEventKind::Mutate, store->object.bindingKey,
                   store->object.text, store->object.placeKind);
        out.events.back().path = store->field;
    } else if (const auto* store = std::get_if<MirStoreIndexInst>(&inst)) {
        out.value(store->index, Context::Read);
        out.value(store->value, Context::Consume);
        out.value(store->object, Context::Read);
        out.simple(MirEventKind::Mutate, store->object.bindingKey,
                   store->object.text, store->object.placeKind);
        out.events.back().path = "*";
    } else if (const auto* ret = std::get_if<MirReturnInst>(&inst)) {
        out.value(ret->value, Context::Consume);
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
        if (scan->borrowsIterable &&
            (!scan->iterable.bindingKey.empty() ||
             !scan->iterableRootKey.empty())) {
            // Shared borrow of the iterable owner for the whole
            // body; the item binding carries it, so owner
            // mutation/move/drop while the item is still used is
            // a borrow conflict (the AST scan token, at liveness
            // precision). The header repeats per iteration; the
            // creation event is exempt from conflicting with the
            // item borrow it re-creates.
            if (stats && (!scan->iterable.bindingKey.empty() ||
                          !scan->iterableRootKey.empty())) {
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
            }
            out.events[borrowIndex].path = scan->iterablePath;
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
    } else if (const auto* choice = std::get_if<MirChoiceMakeInst>(&inst)) {
        for (const MirValue& payload : choice->payloads) {
            out.value(payload, Context::Consume);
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
            const bool mutatingReceiver = tag == "Vec.push" ||
                tag == "Vec.try_push" || tag == "Vec.pop";
            if (mutatingReceiver) {
                out.value(receiver, Context::Read);
                out.simple(MirEventKind::Mutate, receiver.bindingKey,
                           receiver.text, receiver.placeKind);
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
            out.value(arg, Context::CallArg, paramKind);
        }
        if (call->result.has_value() &&
            (call->borrowSourceArg.has_value() || call->borrowFromReceiver)) {
            const MirValue* source = nullptr;
            if (call->borrowFromReceiver &&
                call->builtinReceiver.has_value()) {
                source = &*call->builtinReceiver;
            } else if (call->borrowSourceArg.has_value() &&
                       *call->borrowSourceArg < call->args.size()) {
                source = &call->args[*call->borrowSourceArg];
            }
            if (source) {
                MirOperandEvent event;
                event.kind = call->type.rfind("ref mut", 0) == 0
                    ? MirEventKind::BorrowMut
                    : MirEventKind::Borrow;
                event.key = source->bindingKey;
                event.name = source->text;
                event.valueText = source->text;
                event.placeKind = source->placeKind;
                event.span = out.span;
                event.createsName = *call->result;
                event.provenanceOnly = true;
                out.events.push_back(std::move(event));
            }
        }
    } else if (const auto* field = std::get_if<MirFieldInst>(&inst)) {
        const bool refResult = field->type.rfind("ref mut ", 0) == 0 ||
            field->type.rfind("ref ", 0) == 0;
        if (field->address || refResult) {
            // Place-address projection, or a ref-typed field load:
            // creates a borrow of the object place's field into
            // the result temp (provenance for the binding that
            // adopts the temp, at field-path precision).
            MirOperandEvent event;
            event.kind = field->type.rfind("ref mut ", 0) == 0
                ? MirEventKind::BorrowMut
                : MirEventKind::Borrow;
            event.key = field->object.bindingKey;
            event.name = field->object.text;
            event.valueText = field->object.text;
            event.placeKind = field->object.placeKind;
            event.span = out.span;
            event.createsName = field->result;
            event.path = field->field;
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
            index->type.rfind("ref ", 0) == 0;
        if (index->address || refResult) {
            MirOperandEvent event;
            event.kind = index->type.rfind("ref mut ", 0) == 0
                ? MirEventKind::BorrowMut
                : MirEventKind::Borrow;
            event.key = index->object.bindingKey;
            event.name = index->object.text;
            event.valueText = index->object.text;
            event.placeKind = index->object.placeKind;
            event.span = out.span;
            event.createsName = index->result;
            event.path = "*";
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
