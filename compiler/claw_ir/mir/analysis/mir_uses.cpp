#include "claw_ir/mir/analysis/mir_uses.h"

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
            case MirPlaceKind::Plain:
            case MirPlaceKind::Carrier:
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
        const std::string& createsName = {}) {
        MirOperandEvent event;
        event.kind = classify(operand, context, paramKind);
        event.key = operand.bindingKey;
        event.name = operand.text;
        event.valueText = operand.text;
        event.placeKind = operand.placeKind;
        event.span = span;
        if (event.kind == MirEventKind::Borrow ||
            event.kind == MirEventKind::BorrowMut) {
            event.createsKey = createsKey;
            event.createsName = createsName;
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
    size_t* untrackedCallArgs) {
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
    } else if (const auto* store = std::get_if<MirStoreIndexInst>(&inst)) {
        out.value(store->index, Context::Read);
        out.value(store->value, Context::Consume);
        out.value(store->object, Context::Read);
        out.simple(MirEventKind::Mutate, store->object.bindingKey,
                   store->object.text, store->object.placeKind);
    } else if (const auto* ret = std::get_if<MirReturnInst>(&inst)) {
        out.value(ret->value, Context::Consume);
    } else if (const auto* discard = std::get_if<MirDiscardInst>(&inst)) {
        out.value(discard->value, Context::Read);
    } else if (const auto* drop = std::get_if<MirDropInst>(&inst)) {
        out.simple(MirEventKind::Drop, drop->bindingKey, drop->name);
    } else if (std::get_if<MirDropFlagInst>(&inst)) {
        // Hidden drop-flag store: not a use of the value.
    } else if (const auto* branch = std::get_if<MirBranchInst>(&inst)) {
        out.value(branch->condition, Context::Read);
    } else if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
        out.value(scan->iterable, Context::Read);
    } else if (const auto* scan = std::get_if<MirScanInitInst>(&inst)) {
        out.value(scan->iterable, Context::Read);
    } else if (const auto* pick = std::get_if<MirPickInst>(&inst)) {
        out.value(pick->value, Context::Read);
    } else if (const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
        out.value(tryInst->value, Context::Read);
    } else if (const auto* choice = std::get_if<MirChoiceMakeInst>(&inst)) {
        for (const MirValue& payload : choice->payloads) {
            out.value(payload, Context::Consume);
        }
    } else if (const auto* call = std::get_if<MirCallInst>(&inst)) {
        if (call->builtinReceiver.has_value()) {
            out.value(*call->builtinReceiver, Context::Read);
            // Vec push/try_push/pop mutate the receiver place and may
            // reallocate its buffer, so the borrow analysis must see a
            // mutation, not only a read: a live Span carrier over the
            // same owner conflicts with it.
            const std::string tag = call->builtinTag.value_or("");
            if (tag == "Vec.push" || tag == "Vec.try_push" || tag == "Vec.pop") {
                out.simple(MirEventKind::Mutate, call->builtinReceiver->bindingKey,
                           call->builtinReceiver->text,
                           call->builtinReceiver->placeKind);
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
            if (callee && i < callee->params.size()) {
                out.value(arg, Context::CallArg, callee->params[i].placeKind);
            } else {
                if (untrackedCallArgs && !arg.bindingKey.empty() &&
                    arg.placeKind == MirPlaceKind::Owned &&
                    arg.useKind == MirUseKind::Unknown) {
                    ++*untrackedCallArgs;
                }
                out.value(arg, Context::Read);
            }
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
        if (field->address) {
            // Place-address projection: creates a ref mut borrow of
            // the object place into the result temp.
            MirOperandEvent event;
            event.kind = MirEventKind::BorrowMut;
            event.key = field->object.bindingKey;
            event.name = field->object.text;
            event.valueText = field->object.text;
            event.placeKind = field->object.placeKind;
            event.span = out.span;
            event.createsName = field->result;
            out.events.push_back(std::move(event));
        } else {
            out.value(field->object, Context::Read);
        }
    } else if (const auto* index = std::get_if<MirIndexInst>(&inst)) {
        out.value(index->index, Context::Read);
        if (index->address) {
            MirOperandEvent event;
            event.kind = MirEventKind::BorrowMut;
            event.key = index->object.bindingKey;
            event.name = index->object.text;
            event.valueText = index->object.text;
            event.placeKind = index->object.placeKind;
            event.span = out.span;
            event.createsName = index->result;
            out.events.push_back(std::move(event));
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
