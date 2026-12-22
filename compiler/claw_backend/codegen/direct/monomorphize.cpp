#include "claw_backend/codegen/direct/monomorphize.h"

#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <utility>
#include <variant>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

template <typename... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <typename... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

// Instantiation budget: plain recursion dedupes to one copy, so
// only polymorphic recursion (`f[T]` calling `f[Vec[T]]`) grows
// the set. The cap turns that into a named rejection instead of
// an unbounded expansion.
constexpr std::size_t kMaxInstantiations = 128;

bool is_scalar_type_arg(const std::string& type) {
    static const std::set<std::string> scalars = {
        "Bool", "Char", "Unit", "Float32", "Float64", "USize",
        "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128"};
    return scalars.contains(normalize_direct_type(type));
}

bool is_builtin_bound(const BoundInfo& bound) {
    static const std::set<std::string> builtin = {
        "Show", "Default", "Send", "Sync"};
    if (!builtin.contains(bound.contract)) {
        return false;
    }
    // Identity, when carried, must be the builtin contract
    // itself, never a same-spelled user contract.
    return bound.contractIdentity.empty() ||
        bound.contractIdentity == "builtin::" + bound.contract;
}

using Substitution = std::map<std::string, std::string>;

bool is_ident_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// Replace whole type-parameter tokens in a type spelling:
// `T`, `ref T`, `Vec[T]`, `fn(T) -> T`, `Array[T, 4]`. A token
// qualified with `::` is a module type that happens to share
// the name and is left alone.
std::string substitute_type(const std::string& text, const Substitution& subst) {
    if (subst.empty()) {
        return text;
    }
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (std::isalpha(static_cast<unsigned char>(text[i])) != 0 || text[i] == '_') {
            std::size_t j = i;
            while (j < text.size() && is_ident_char(text[j])) {
                ++j;
            }
            const std::string token = text.substr(i, j - i);
            const bool qualified = i >= 2 && text[i - 1] == ':' && text[i - 2] == ':';
            const auto found = subst.find(token);
            if (!qualified && found != subst.end()) {
                out += found->second;
            } else {
                out += token;
            }
            i = j;
        } else {
            out += text[i++];
        }
    }
    return out;
}

bool mentions_param(const std::string& text, const Substitution& subst) {
    return substitute_type(text, subst) != text;
}

void substitute_value(LirValue& value, const Substitution& subst) {
    value.type = substitute_type(value.type, subst);
}

void substitute_inst(LirInst& inst, const Substitution& subst) {
    std::visit(Overloaded{
        [&](LirObjectInst& v) { v.type = substitute_type(v.type, subst); },
        [&](LirPhiInst& v) {
            v.type = substitute_type(v.type, subst);
            for (auto& input : v.inputs) substitute_value(input.value, subst);
        },
        [&](LirBoundsCheckInst& v) {
            if (v.receiver) substitute_value(*v.receiver, subst);
            for (auto& arg : v.args) substitute_value(arg, subst);
        },
        [&](LirStoreInst& v) { substitute_value(v.value, subst); },
        [&](LirStoreFieldInst& v) {
            substitute_value(v.object, subst);
            substitute_value(v.value, subst);
        },
        [&](LirReturnInst& v) { substitute_value(v.value, subst); },
        [&](LirDiscardInst& v) { substitute_value(v.value, subst); },
        [&](LirDropInst& v) { v.type = substitute_type(v.type, subst); },
        [&](LirDropFlagInst&) {},
        [&](LirBranchInst& v) { substitute_value(v.condition, subst); },
        [&](LirGotoInst&) {},
        [&](LirIterNextInst& v) {
            v.itemType = substitute_type(v.itemType, subst);
            substitute_value(v.iterable, subst);
        },
        [&](LirScanInitInst& v) {
            v.itemType = substitute_type(v.itemType, subst);
            substitute_value(v.iterable, subst);
        },
        [&](LirSwitchInst& v) { substitute_value(v.value, subst); },
        [&](LirTryInst& v) { substitute_value(v.value, subst); },
        [&](LirChoiceMakeInst& v) {
            v.type = substitute_type(v.type, subst);
            for (auto& payload : v.payloads) substitute_value(payload, subst);
        },
        [&](LirBreakInst&) {},
        [&](LirContinueInst&) {},
        [&](LirCallInst& v) {
            // `T.default()` names the parameter as the receiver
            // type; a binding receiver (`value.show()`) is a
            // lowercase name and never a type parameter token.
            for (const auto& [param, concrete] : subst) {
                if (v.callee == param) {
                    v.callee = concrete;
                } else if (v.callee.starts_with(param + ".")) {
                    v.callee = concrete + v.callee.substr(param.size());
                }
            }
            for (auto& arg : v.args) substitute_value(arg, subst);
            v.type = substitute_type(v.type, subst);
            if (v.builtinReceiver) substitute_value(*v.builtinReceiver, subst);
            for (auto& arg : v.typeArgs) arg = substitute_type(arg, subst);
        },
        [&](LirFieldInst& v) {
            substitute_value(v.object, subst);
            v.type = substitute_type(v.type, subst);
        },
        [&](LirIndexInst& v) {
            substitute_value(v.object, subst);
            substitute_value(v.index, subst);
            v.type = substitute_type(v.type, subst);
        },
        [&](LirStrRangeViewInst& v) {
            substitute_value(v.receiver, subst);
            substitute_value(v.range, subst);
            v.type = substitute_type(v.type, subst);
        },
        [&](LirStoreIndexInst& v) {
            substitute_value(v.object, subst);
            substitute_value(v.index, subst);
            substitute_value(v.value, subst);
        },
        [&](LirUnaryInst& v) {
            substitute_value(v.operand, subst);
            v.type = substitute_type(v.type, subst);
        },
        [&](LirBinaryInst& v) {
            substitute_value(v.left, subst);
            substitute_value(v.right, subst);
            v.type = substitute_type(v.type, subst);
        },
        [&](LirDefectInst&) {},
    }, inst);
}

// A signature type is inside the slice when it is concrete, or
// exactly the parameter / a borrow of it, so the ABI pass kind
// is known exactly after substitution. A nested generic type
// (`Vec[T]`, `Maybe[T]`, `Box[T]`, `fn(T) -> T`) keeps the
// template's unresolved pass kind and stays staged.
bool signature_type_in_slice(const std::string& type, const Substitution& subst) {
    const std::string normalized = normalize_direct_type(type);
    if (!mentions_param(normalized, subst)) {
        return true;
    }
    for (const auto& [param, concrete] : subst) {
        (void)concrete;
        if (normalized == param || normalized == "ref " + param ||
            normalized == "ref mut " + param) {
            return true;
        }
    }
    return false;
}

AbiPassKind substituted_pass_kind(const std::string& substituted_type) {
    const std::string normalized = normalize_direct_type(substituted_type);
    if (normalized == "Unit") {
        return AbiPassKind::Void;
    }
    if (is_direct_ref_type(normalized)) {
        return AbiPassKind::Borrow;
    }
    return AbiPassKind::Scalar;
}

std::string encode_type_arg(const std::string& type) {
    std::string out;
    for (const char c : normalize_direct_type(type)) {
        out += is_ident_char(c) ? c : '_';
    }
    return out;
}

struct Monomorphizer {
    const LirProgram& input;
    // Template identity is the linkage symbol; the bare name is
    // kept only while unique, mirroring admission.
    std::map<std::string, const LirFunction*> templates_by_symbol;
    std::map<std::string, const LirFunction*> templates_by_name;
    // Template symbol -> index of its module in the input, so an
    // instantiation joins the module that defined the template
    // even when a function's moduleName spelling differs from
    // the module's own name.
    std::map<std::string, std::size_t> template_module;
    std::set<std::string> existing_symbols;
    // (template symbol, type arguments) -> instantiation symbol.
    std::map<std::string, std::string> instantiations;
    std::map<std::string, std::string> instantiation_names;
    // Instantiated bodies, appended to the template's module.
    std::map<std::size_t, std::vector<LirFunction>> emitted;
    std::size_t emitted_count = 0;

    explicit Monomorphizer(const LirProgram& program) : input(program) {
        for (std::size_t m = 0; m < input.modules.size(); ++m) {
            const LirModule& module = input.modules[m];
            for (const LirDecl& decl : module.decls) {
                if (const auto* fn = std::get_if<LirFunction>(&decl)) {
                    existing_symbols.insert(fn->linkage.symbol);
                    if (!fn->typeParams.empty()) {
                        templates_by_symbol[fn->linkage.symbol] = fn;
                        template_module[fn->linkage.symbol] = m;
                        if (templates_by_name.contains(fn->name)) {
                            templates_by_name[fn->name] = nullptr;
                        } else {
                            templates_by_name[fn->name] = fn;
                        }
                    }
                }
            }
        }
    }

    [[noreturn]] void reject_staged(
        const LirFunction& caller, const LirCallInst& call,
        const std::string& reason, const std::string& hint) const {
        reject_admission(
            "function '" + caller.name + "': generic call '" + call.callee +
            "' is not supported by the native backend yet: generic "
            "monomorphization lowering is staged for " + reason +
            " (frontend tracking only); " + hint);
    }

    const LirFunction* resolve_template(const LirCallInst& call) const {
        if (!call.calleeSymbol.empty()) {
            const auto found = templates_by_symbol.find(call.calleeSymbol);
            if (found != templates_by_symbol.end()) {
                return found->second;
            }
        }
        const auto found = templates_by_name.find(call.callee);
        return found != templates_by_name.end() ? found->second : nullptr;
    }

    // Instantiate one call, rewriting it to a direct call to the
    // concrete copy. The copy's own generic calls are rewritten
    // recursively before it is emitted.
    void instantiate_call(LirFunction& caller, LirCallInst& call) {
        const LirFunction* templ = resolve_template(call);
        if (templ == nullptr) {
            reject_staged(caller, call,
                "a generic call whose template does not resolve",
                "call a concrete function today.");
        }
        if (!templ->contractName.empty()) {
            reject_staged(caller, call,
                "generic contract methods",
                "call a concrete method today.");
        }
        if (call.typeArgs.size() != templ->typeParams.size()) {
            reject_staged(caller, call,
                "a generic call without one type argument per parameter",
                "call a concrete function today.");
        }
        Substitution subst;
        for (std::size_t i = 0; i < templ->typeParams.size(); ++i) {
            const std::string concrete = normalize_direct_type(call.typeArgs[i]);
            if (!is_scalar_type_arg(concrete)) {
                reject_staged(caller, call,
                    "type argument '" + call.typeArgs[i] +
                        "' (only concrete scalar type arguments lower "
                        "natively in this slice; owned, aggregate, and "
                        "text type arguments are staged)",
                    "instantiate it with a scalar type, or write the "
                    "concrete function by hand today.");
            }
            subst[templ->typeParams[i]] = concrete;
        }
        for (const BoundInfo& bound : templ->bounds) {
            if (!is_builtin_bound(bound)) {
                reject_staged(caller, call,
                    "the user contract bound '" + bound.param + ": " +
                        bound.contract + "' (only the builtin Show, "
                        "Default, Send, and Sync bounds lower natively "
                        "in this slice)",
                    "bound it by a builtin contract, or write the "
                    "concrete function by hand today.");
            }
        }
        for (const LirParam& param : templ->params) {
            if (!signature_type_in_slice(param.type, subst)) {
                reject_staged(caller, call,
                    "the nested generic parameter type '" + param.type +
                        "' (a parameter must be concrete, `T`, `ref T`, "
                        "or `ref mut T` in this slice)",
                    "pass the scalar value itself, or write the "
                    "concrete function by hand today.");
            }
        }
        if (!signature_type_in_slice(templ->returnType, subst)) {
            reject_staged(caller, call,
                "the nested generic return type '" + templ->returnType +
                    "' (a return must be concrete, `T`, `ref T`, or "
                    "`ref mut T` in this slice)",
                "return the scalar value itself, or write the "
                "concrete function by hand today.");
        }

        // Key and mangled suffix follow parameter declaration
        // order, so one instantiation set is one identity.
        std::string key = templ->linkage.symbol;
        std::string suffix = "$mono$";
        for (const std::string& param : templ->typeParams) {
            key += "\n" + subst[param];
            if (suffix.size() > 6) {
                suffix += "$";
            }
            suffix += encode_type_arg(subst[param]);
        }

        const auto existing = instantiations.find(key);
        std::string symbol;
        std::string name;
        if (existing != instantiations.end()) {
            symbol = existing->second;
            name = instantiation_names[key];
        } else {
            if (emitted_count >= kMaxInstantiations) {
                reject_staged(caller, call,
                    "more than " + std::to_string(kMaxInstantiations) +
                        " distinct instantiations (polymorphic "
                        "recursion expands without bound)",
                    "make the recursion concrete at one type today.");
            }
            symbol = templ->linkage.symbol + suffix;
            name = templ->name + suffix;
            if (existing_symbols.contains(symbol)) {
                reject_staged(caller, call,
                    "an instantiation symbol that collides with '" +
                        symbol + "'",
                    "rename the generic function today.");
            }
            existing_symbols.insert(symbol);
            // Register before rewriting the body so plain
            // recursion dedupes onto this same copy.
            instantiations[key] = symbol;
            instantiation_names[key] = name;
            ++emitted_count;

            LirFunction copy = *templ;
            copy.name = name;
            copy.typeParams.clear();
            copy.bounds.clear();
            copy.contractName.clear();
            copy.linkage.symbol = symbol;
            copy.linkage.linkage = LinkageKind::Internal;
            for (LirParam& param : copy.params) {
                const bool mentions = mentions_param(param.type, subst);
                param.type = substitute_type(param.type, subst);
                if (mentions) {
                    param.passKind = substituted_pass_kind(param.type);
                }
            }
            const bool return_mentions = mentions_param(copy.returnType, subst);
            copy.returnType = substitute_type(copy.returnType, subst);
            if (return_mentions) {
                copy.returnPassKind = substituted_pass_kind(copy.returnType);
            }
            // A closure mentioning a parameter must be named
            // before substitution erases the mention: its
            // outlined body is a separate function that still
            // carries the parameter type, and instantiating it
            // is the closure slice, not this one. A closure
            // whose signature and captures are concrete lowers
            // as-is.
            for (const LirBlock& block : copy.blocks) {
                for (const LirInst& inst : block.insts) {
                    const auto* call = std::get_if<LirCallInst>(&inst);
                    if (call == nullptr) {
                        continue;
                    }
                    const std::string tag = call->builtinTag.value_or("");
                    if (tag != "Closure.create" &&
                        tag != "Closure.create_move") {
                        continue;
                    }
                    bool mentions = mentions_param(call->type, subst);
                    for (const LirValue& arg : call->args) {
                        mentions =
                            mentions || mentions_param(arg.type, subst);
                    }
                    if (mentions) {
                        reject_admission(
                            "function '" + templ->name +
                            "': a closure that mentions a type "
                            "parameter is not supported by the "
                            "native backend yet: generic "
                            "monomorphization lowering is staged "
                            "for closures that mention a type "
                            "parameter (frontend tracking only); "
                            "move the closure into a concrete "
                            "function today.");
                    }
                }
            }
            for (LirBlock& block : copy.blocks) {
                for (LirInst& inst : block.insts) {
                    substitute_inst(inst, subst);
                }
            }
            // The body's own generic calls instantiate against
            // the substituted type arguments; a generic method
            // call or a closure mentioning a parameter stays
            // staged by name.
            rewrite_body(copy, subst);
            emitted[template_module[templ->linkage.symbol]].push_back(std::move(copy));
        }

        call.callee = name;
        call.calleeSymbol = symbol;
        call.builtinTag.reset();
        call.kind = LirCallKind::Direct;
        call.safety = LirSafetyTag::None;
        call.hook.clear();
        call.contractName.clear();
        call.typeArgs.clear();
    }

    // Rewrite every generic call in one concrete body. `subst`
    // is the enclosing instantiation's substitution (empty for a
    // hand-written function), used only to name staged closures.
    void rewrite_body(LirFunction& function, const Substitution& subst) {
        for (LirBlock& block : function.blocks) {
            for (LirInst& inst : block.insts) {
                auto* call = std::get_if<LirCallInst>(&inst);
                if (call == nullptr) {
                    continue;
                }
                const std::string tag = call->builtinTag.value_or("");
                if (tag == "Generic.call") {
                    instantiate_call(function, *call);
                } else if (tag == "Generic.method" && !subst.empty()) {
                    // Inside an instantiated body the receiver is
                    // concrete, but generic-impl method lowering
                    // is its own slice; name it here so the
                    // template drop below cannot hide it. A
                    // generic method call in hand-written code
                    // keeps admission's named rejection.
                    reject_staged(function, *call,
                        "generic methods (a method of a generic "
                        "`implements` block called from a generic "
                        "function)",
                        "call a concrete method today.");
                }
            }
        }
    }
};

bool is_closure_body(const LirFunction& function) {
    return function.name.starts_with("closure#");
}

} // namespace

LirProgram monomorphize_direct_program(const LirProgram& program) {
    Monomorphizer mono(program);
    LirProgram out;
    out.entryModule = program.entryModule;
    out.entrySymbol = program.entrySymbol;

    // First pass: copy every non-template declaration, rewriting
    // generic calls in hand-written bodies. Templates (generic
    // functions and generic-impl methods) are dropped whether
    // or not anything called them, so an unused template cannot
    // poison the native build; called ones were instantiated
    // above the drop. Closure bodies are held back until the
    // kept bodies' references are known.
    std::map<std::size_t, std::vector<LirFunction>> held_closures;
    for (std::size_t m = 0; m < program.modules.size(); ++m) {
        const LirModule& module = program.modules[m];
        LirModule lowered;
        lowered.name = module.name;
        for (const LirDecl& decl : module.decls) {
            if (const auto* fn = std::get_if<LirFunction>(&decl)) {
                if (!fn->typeParams.empty()) {
                    continue;
                }
                if (is_closure_body(*fn)) {
                    held_closures[m].push_back(*fn);
                    continue;
                }
                LirFunction copy = *fn;
                mono.rewrite_body(copy, {});
                lowered.decls.push_back(std::move(copy));
            } else {
                lowered.decls.push_back(decl);
            }
        }
        out.modules.push_back(std::move(lowered));
    }

    // Instantiations join their template's module. Their bodies
    // were already rewritten (nested instantiations included),
    // so this only appends. `appended` tracks how many copies
    // per module already moved out, because rewriting a kept
    // closure body below can emit more.
    std::map<std::size_t, std::size_t> appended;
    const auto append_emitted = [&]() {
        for (std::size_t m = 0; m < out.modules.size(); ++m) {
            LirModule& module = out.modules[m];
            const auto found = mono.emitted.find(m);
            if (found == mono.emitted.end()) {
                continue;
            }
            std::size_t& done = appended[m];
            while (done < found->second.size()) {
                module.decls.push_back(std::move(found->second[done++]));
            }
        }
    };
    append_emitted();

    // A closure body survives only when a kept body creates it.
    // One outlined from a dropped template (or from another
    // dropped closure) is dropped with it instead of poisoning
    // admission with unresolved parameter types. Fixpoint,
    // because a kept closure may call a generic function whose
    // instantiation creates another closure, and vice versa.
    std::set<std::string> referenced_closures;
    std::set<std::string> kept_closures;
    const auto collect_refs = [&](const LirFunction& fn) {
        for (const LirBlock& block : fn.blocks) {
            for (const LirInst& inst : block.insts) {
                if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                    const std::string tag = call->builtinTag.value_or("");
                    if (tag == "Closure.create" || tag == "Closure.create_move") {
                        referenced_closures.insert(call->calleeSymbol);
                        referenced_closures.insert(call->callee);
                    }
                }
            }
        }
    };
    bool progress = true;
    while (progress) {
        progress = false;
        for (const LirModule& module : out.modules) {
            for (const LirDecl& decl : module.decls) {
                if (const auto* fn = std::get_if<LirFunction>(&decl)) {
                    collect_refs(*fn);
                }
            }
        }
        for (auto& [module_index, closures] : held_closures) {
            for (LirFunction& fn : closures) {
                if (kept_closures.contains(fn.linkage.symbol) ||
                    !(referenced_closures.contains(fn.linkage.symbol) ||
                      referenced_closures.contains(fn.name))) {
                    continue;
                }
                kept_closures.insert(fn.linkage.symbol);
                // A kept closure body may itself call a generic
                // function at concrete types; instantiate those
                // too, appending any new copies to their module.
                mono.rewrite_body(fn, {});
                out.modules[module_index].decls.push_back(std::move(fn));
                progress = true;
            }
        }
        append_emitted();
    }
    return out;
}

} // namespace claw::codegen::direct
