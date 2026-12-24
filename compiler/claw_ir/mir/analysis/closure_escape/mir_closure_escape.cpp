#include "claw_ir/mir/analysis/closure_escape/mir_closure_escape.h"

#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace claw::frontend::mir_analysis {

namespace {

struct FunctionRef {
    const MirModule* module = nullptr;
    const MirFunction* function = nullptr;
};

// Binding identity, mirroring admission: the backend binding key
// when lowering stamped one, else the source/temp name (ordinary
// parameters and result temps are keyless and unique by name
// inside one function).
std::string identity(const std::string& bindingKey, const std::string& name) {
    return bindingKey.empty() ? name : bindingKey;
}

std::string valueIdentity(const MirValue& value) {
    return identity(value.bindingKey, value.text);
}

bool isOutlinedClosure(const MirFunction& function) {
    return function.name.rfind("closure#", 0) == 0;
}

// True when a type spelling mentions one of the function's
// type parameters as a whole token (`ref mut T`, `Box[T]`).
bool mentionsTypeParam(
    const MirFunction& function, const std::string& type) {
    const auto isTokenChar = [](char c) {
        return c == '_' || (c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    for (const std::string& param : function.typeParams) {
        size_t at = type.find(param);
        while (at != std::string::npos) {
            const bool leftOk = at == 0 || !isTokenChar(type[at - 1]);
            const size_t after = at + param.size();
            const bool rightOk =
                after >= type.size() || !isTokenChar(type[after]);
            if (leftOk && rightOk) {
                return true;
            }
            at = type.find(param, at + 1);
        }
    }
    return false;
}

// (function index, parameter index) -> the parameter value may
// escape inside that function.
using ParamEscapes = std::map<std::pair<size_t, size_t>, bool>;

struct EscapeAnalysis {
    std::vector<FunctionRef> functions;
    std::unordered_map<const MirFunction*, size_t> indexByFunction;
    const MirSignatures* signatures = nullptr;
    ParamEscapes paramEscapes;

    const FunctionRef* resolve(const MirCallInst& call) const {
        if (call.calleeSymbol.empty()) {
            return nullptr;
        }
        const auto found = signatures->bySymbol.find(call.calleeSymbol);
        if (found == signatures->bySymbol.end()) {
            return nullptr;
        }
        const auto index = indexByFunction.find(found->second);
        return index == indexByFunction.end()
            ? nullptr
            : &functions[index->second];
    }

    size_t indexOf(const FunctionRef& ref) const {
        return static_cast<size_t>(&ref - functions.data());
    }

    // True when handing a derived value to parameter `param` of
    // `callee` is proven non-escaping by the summary.
    bool forwardsSafely(const FunctionRef& callee, size_t param) const {
        const auto found = paramEscapes.find({indexOf(callee), param});
        return found != paramEscapes.end() && !found->second;
    }

    // Tracks identities derived from `seed` inside `function`;
    // true when a derived value escapes. The use classification
    // mirrors admission's derived_value_escapes over LIR, with
    // MIR binding initialization as the local-slot store.
    bool derivedValueEscapes(
        const MirFunction& function, const std::string& seed) const {
        std::unordered_set<std::string> derived{seed};
        bool changed = true;
        while (changed) {
            changed = false;
            for (const MirBlock& block : function.blocks) {
                for (const MirInst& inst : block.insts) {
                    const auto isDerived = [&](const MirValue& value) {
                        return derived.contains(valueIdentity(value));
                    };
                    const auto propagate = [&](const std::string& target) {
                        if (!target.empty() &&
                            derived.insert(target).second) {
                            changed = true;
                        }
                    };
                    if (const auto* binding =
                            std::get_if<MirBindingInst>(&inst)) {
                        if (binding->init.has_value() &&
                            isDerived(*binding->init)) {
                            propagate(identity(
                                binding->bindingKey, binding->name));
                        }
                    } else if (
                        const auto* store = std::get_if<MirStoreInst>(&inst)) {
                        if (isDerived(store->value)) {
                            if (store->throughBorrow) {
                                return true;
                            } else {
                                propagate(identity(
                                    store->targetBindingKey, store->target));
                            }
                        }
                    } else if (
                        const auto* call = std::get_if<MirCallInst>(&inst)) {
                        const std::string tag =
                            call->builtinTag.value_or("");
                        if (tag == "Closure.call") {
                            // Calling the derived closure is the
                            // local use; handing it to another
                            // closure as an argument is not: that
                            // closure's parameter is unknown here,
                            // exactly as admission treats it.
                            for (const MirValue& arg : call->args) {
                                if (isDerived(arg)) {
                                    return true;
                                }
                            }
                            continue;
                        }
                        if (tag == "Closure.create" ||
                            tag == "Closure.create_move") {
                            // Captured by another closure: the
                            // derived value now lives in that
                            // closure's environment.
                            for (const MirValue& arg : call->args) {
                                if (isDerived(arg)) {
                                    return true;
                                }
                            }
                            continue;
                        }
                        const FunctionRef* callee =
                            tag.empty() || tag == "Generic.call" ||
                                    tag == "Generic.method"
                                ? resolve(*call)
                                : nullptr;
                        // Bound-contract dispatch: an unresolved
                        // Generic.method whose receiver type
                        // mentions an enclosing type parameter
                        // names no implementation in the program
                        // (the concrete receiver decides after
                        // monomorphization). Treating it as an
                        // escape would false-reject a borrow
                        // closure forwarded to a bound whose
                        // instantiated implementation only calls
                        // it, so it is optimistic here and
                        // admission decides; every other
                        // unresolved call is an escape.
                        const bool boundDispatch =
                            tag == "Generic.method" && callee == nullptr &&
                            call->builtinReceiver.has_value() &&
                            mentionsTypeParam(
                                function,
                                call->builtinReceiver->type);
                        if (call->builtinReceiver.has_value() &&
                            isDerived(*call->builtinReceiver)) {
                            // A generic method's receiver is its
                            // `self` parameter (parameter 0); any
                            // other builtin receiver (push, alloc,
                            // Show, ...) keeps the value.
                            if (!boundDispatch &&
                                (callee == nullptr ||
                                 tag != "Generic.method" ||
                                 !forwardsSafely(*callee, 0))) {
                                return true;
                            }
                        }
                        // A generic method spells its receiver as
                        // the builtin receiver, so explicit
                        // arguments start at parameter 1; every
                        // other resolved call (free function, or
                        // a method whose receiver is args[0])
                        // aligns arguments with parameters.
                        const size_t paramOffset =
                            tag == "Generic.method" ? 1 : 0;
                        for (size_t a = 0; a < call->args.size(); ++a) {
                            if (!isDerived(call->args[a])) {
                                continue;
                            }
                            if (!boundDispatch &&
                                (callee == nullptr ||
                                 !forwardsSafely(
                                     *callee, a + paramOffset))) {
                                return true;
                            }
                        }
                    } else if (
                        const auto* ret = std::get_if<MirReturnInst>(&inst)) {
                        if (isDerived(ret->value)) {
                            return true;
                        }
                    } else if (
                        const auto* field =
                            std::get_if<MirStoreFieldInst>(&inst)) {
                        if (isDerived(field->object) ||
                            isDerived(field->value)) {
                            return true;
                        }
                    } else if (
                        const auto* index =
                            std::get_if<MirStoreIndexInst>(&inst)) {
                        if (isDerived(index->object) ||
                            isDerived(index->index) ||
                            isDerived(index->value)) {
                            return true;
                        }
                    } else if (
                        const auto* choice =
                            std::get_if<MirChoiceMakeInst>(&inst)) {
                        for (const MirValue& payload : choice->payloads) {
                            if (isDerived(payload)) {
                                return true;
                            }
                        }
                    } else if (
                        const auto* branch =
                            std::get_if<MirBranchInst>(&inst)) {
                        if (isDerived(branch->condition)) {
                            return true;
                        }
                    } else if (
                        const auto* scan = std::get_if<MirScanInst>(&inst)) {
                        if (isDerived(scan->iterable)) {
                            return true;
                        }
                    } else if (
                        const auto* scan =
                            std::get_if<MirScanInitInst>(&inst)) {
                        if (isDerived(scan->iterable)) {
                            return true;
                        }
                    } else if (
                        const auto* pick = std::get_if<MirPickInst>(&inst)) {
                        if (isDerived(pick->value)) {
                            return true;
                        }
                    } else if (
                        const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
                        if (isDerived(tryInst->value)) {
                            return true;
                        }
                    } else if (
                        const auto* field = std::get_if<MirFieldInst>(&inst)) {
                        if (isDerived(field->object)) {
                            return true;
                        }
                    } else if (
                        const auto* index = std::get_if<MirIndexInst>(&inst)) {
                        if (isDerived(index->object) ||
                            isDerived(index->index)) {
                            return true;
                        }
                    } else if (
                        const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
                        if (isDerived(unary->operand)) {
                            return true;
                        }
                    } else if (
                        const auto* binary =
                            std::get_if<MirBinaryInst>(&inst)) {
                        if (isDerived(binary->left) ||
                            isDerived(binary->right)) {
                            return true;
                        }
                    }
                    // Discard/drop/drop-flag/goto/stop/skip carry
                    // no derived value operand that can escape:
                    // dropping the closure cannot keep it alive.
                }
            }
        }
        return false;
    }

    // Fixpoint: a parameter escapes when the value derived from
    // it escapes inside its function. Starting from
    // non-escaping and only marking escapes keeps forwarding
    // and (mutual) recursion admitted while a storing/returning
    // callee poisons every parameter that forwards to it. Every
    // parameter is summarized: a generic type parameter can be
    // instantiated with a closure type, and the summary is only
    // consulted for a borrow-closure argument, which type
    // checking only admits where a closure value fits.
    void computeParamEscapes() {
        for (size_t f = 0; f < functions.size(); ++f) {
            for (size_t p = 0;
                 p < functions[f].function->params.size(); ++p) {
                paramEscapes[{f, p}] = false;
            }
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t f = 0; f < functions.size(); ++f) {
                const MirFunction& function = *functions[f].function;
                for (size_t p = 0; p < function.params.size(); ++p) {
                    bool& escapes = paramEscapes[{f, p}];
                    if (escapes) {
                        continue;
                    }
                    const std::string seed = identity(
                        function.params[p].bindingKey,
                        function.params[p].name);
                    if (derivedValueEscapes(function, seed)) {
                        escapes = true;
                        changed = true;
                    }
                }
            }
        }
    }

    // Functions whose borrow-closure creations are reported:
    // ordinary functions are roots (admission validates every
    // admitted function, called or not); a generic template or
    // an outlined closure body is reachable only when reachable
    // code references its symbol, mirroring monomorphization
    // dropping uninstantiated templates and unreferenced
    // outlined bodies before admission.
    std::unordered_set<size_t> reachableFunctions() const {
        std::unordered_set<size_t> reachable;
        std::vector<size_t> work;
        for (size_t f = 0; f < functions.size(); ++f) {
            const MirFunction& function = *functions[f].function;
            if (function.typeParams.empty() &&
                !isOutlinedClosure(function)) {
                reachable.insert(f);
                work.push_back(f);
            }
        }
        while (!work.empty()) {
            const size_t f = work.back();
            work.pop_back();
            for (const MirBlock& block : functions[f].function->blocks) {
                for (const MirInst& inst : block.insts) {
                    const auto* call = std::get_if<MirCallInst>(&inst);
                    if (call == nullptr || call->calleeSymbol.empty()) {
                        continue;
                    }
                    const FunctionRef* callee = resolve(*call);
                    if (callee != nullptr &&
                        reachable.insert(indexOf(*callee)).second) {
                        work.push_back(indexOf(*callee));
                    }
                }
            }
        }
        return reachable;
    }
};

} // namespace

std::vector<MirFinding> checkMirClosureEscapes(
    const MirProgram& program, const MirSignatures& signatures) {
    EscapeAnalysis analysis;
    analysis.signatures = &signatures;
    for (const MirModule& module : program.modules) {
        for (const MirDecl& decl : module.decls) {
            if (const auto* fn = std::get_if<MirFunction>(&decl)) {
                const size_t index = analysis.functions.size();
                analysis.functions.push_back(FunctionRef{&module, fn});
                analysis.indexByFunction.emplace(fn, index);
            }
        }
    }
    const std::unordered_set<size_t> reachable =
        analysis.reachableFunctions();
    // The summary is only consulted for a borrow-capture
    // creation in reachable code; a program without one (the
    // common case) pays no fixpoint.
    bool anyBorrowCreation = false;
    for (size_t f = 0; f < analysis.functions.size() && !anyBorrowCreation;
         ++f) {
        if (!reachable.contains(f)) {
            continue;
        }
        for (const MirBlock& block :
             analysis.functions[f].function->blocks) {
            for (const MirInst& inst : block.insts) {
                const auto* call = std::get_if<MirCallInst>(&inst);
                if (call != nullptr && call->builtinTag.has_value() &&
                    *call->builtinTag == "Closure.create" &&
                    !call->args.empty()) {
                    anyBorrowCreation = true;
                    break;
                }
            }
            if (anyBorrowCreation) {
                break;
            }
        }
    }
    if (!anyBorrowCreation) {
        return {};
    }
    analysis.computeParamEscapes();

    std::vector<MirFinding> findings;
    for (size_t f = 0; f < analysis.functions.size(); ++f) {
        if (!reachable.contains(f)) {
            continue;
        }
        const FunctionRef& ref = analysis.functions[f];
        const MirFunction& function = *ref.function;
        for (const MirBlock& block : function.blocks) {
            for (const MirInst& inst : block.insts) {
                const auto* call = std::get_if<MirCallInst>(&inst);
                if (call == nullptr || !call->builtinTag.has_value() ||
                    *call->builtinTag != "Closure.create" ||
                    call->args.empty() || !call->result.has_value()) {
                    // Non-capturing closures own no environment
                    // and may escape freely; `move` closures own
                    // their captures. Only a borrow capture can
                    // dangle.
                    continue;
                }
                if (!analysis.derivedValueEscapes(
                        function, *call->result)) {
                    continue;
                }
                MirFinding finding;
                finding.severity = MirFindingSeverity::Definite;
                finding.code = "borrow-closure-escape";
                finding.moduleName = ref.module->name;
                finding.sourcePath = ref.module->sourcePath;
                finding.functionName = function.name;
                finding.blockLabel = block.label;
                finding.span = call->span;
                if (finding.span.line == 0) {
                    finding.span = IrSpan{
                        function.spanLine, function.spanColumn};
                }
                // The same wording admission gives this escape,
                // so check and build print one diagnostic.
                finding.message =
                    "This borrow-capture closure escapes its owner: "
                    "it is stored, returned, captured, or called "
                    "after a captured owner is gone, so it may be "
                    "called through a dangling environment. Hint: "
                    "write `move |...| ...` to take ownership of "
                    "the captures, or keep the closure local and "
                    "only call it (or pass it to a parameter that "
                    "only calls it).";
                findings.push_back(std::move(finding));
            }
        }
    }
    return findings;
}

} // namespace claw::frontend::mir_analysis
