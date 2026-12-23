#include "claw_backend/codegen/direct/monomorphize.h"

#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>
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

bool is_scalar_spelling(const std::string& type) {
    static const std::set<std::string> scalars = {
        "Bool", "Char", "Float32", "Float64", "USize",
        "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128"};
    return scalars.contains(normalize_direct_type(type));
}

// Synthetic builtin Result/Maybe template copies ride in every
// module; for type resolution they are one type, exactly as
// admission's program collection treats them. A user choice
// reusing the name with a different shape stays ambiguous.
bool is_synthetic_builtin_choice(const LirChoice& choice) {
    if (!choice.layout.has_value() || !choice.layout->isTemplate) {
        return false;
    }
    const auto case_is = [](const LirChoiceCase& item, const char* name,
                            std::initializer_list<const char*> payloads) {
        if (item.name != name || item.payloadTypes.size() != payloads.size()) {
            return false;
        }
        std::size_t i = 0;
        for (const char* payload : payloads) {
            if (item.payloadTypes[i++] != payload) {
                return false;
            }
        }
        return true;
    };
    if (choice.name == "Result") {
        return choice.typeParams == std::vector<std::string>{"T", "E"} &&
            choice.cases.size() == 2 && case_is(choice.cases[0], "Ok", {"T"}) &&
            case_is(choice.cases[1], "Fail", {"E"});
    }
    if (choice.name == "Maybe") {
        return choice.typeParams == std::vector<std::string>{"T"} &&
            choice.cases.size() == 2 && case_is(choice.cases[0], "None", {}) &&
            case_is(choice.cases[1], "Some", {"T"});
    }
    return false;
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

// ABI pass kind of a substituted concrete type, mirroring the
// frontend layout classification a hand-written concrete
// function carries: Unit is void, scalars are scalar, a borrow
// is borrow (a `Str` view is the direct fat pointer its
// normalization folds to), and every other admitted type is
// direct up to two pointer slots, indirect beyond. The size
// comes from admission's own type resolution over the program's
// shape/choice declarations, so the copy's signature matches
// the concrete equivalent exactly. A type admission cannot
// resolve (Float128, a view shape, a raw handle, a still-generic
// spelling) has no pass kind and stays staged by name.
std::optional<AbiPassKind> substituted_pass_kind(
    const DirectProgram& types, const std::string& substituted_type) {
    const std::string normalized = normalize_direct_type(substituted_type);
    if (normalized == "Unit") {
        return AbiPassKind::Void;
    }
    if (normalized == "Str") {
        return AbiPassKind::Direct;
    }
    if (is_direct_ref_type(normalized)) {
        return resolve_direct_type(types, normalized).has_value()
            ? std::optional<AbiPassKind>(AbiPassKind::Borrow)
            : std::nullopt;
    }
    if (is_scalar_spelling(normalized)) {
        return AbiPassKind::Scalar;
    }
    const auto resolved = resolve_direct_type(types, normalized);
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    return resolved->size_bytes <= 16 && resolved->align_bytes <= 8
        ? AbiPassKind::Direct
        : AbiPassKind::Indirect;
}

bool type_resolves_natively(
    const DirectProgram& types, const std::string& type) {
    return substituted_pass_kind(types, type).has_value();
}

// Mangled instantiation suffix. Scalar spellings keep their
// slice-1 form (`$mono$Int32`); underscores and punctuation are
// escaped so distinct type arguments (`Box[Int32]` versus a
// shape spelled `Box_Int32_`) never share one symbol.
std::string encode_type_arg(const std::string& type) {
    std::string out;
    for (const char c : normalize_direct_type(type)) {
        if (c == '_') {
            out += "__";
        } else if (is_ident_char(c)) {
            out += c;
        } else {
            static const char* hex = "0123456789abcdef";
            const auto byte = static_cast<unsigned char>(c);
            out += "_x";
            out += hex[byte >> 4];
            out += hex[byte & 0xf];
            out += '_';
        }
    }
    return out;
}

// Split a type spelling into its head and bracket arguments:
// `pair::Pair[T, Int32]` -> (`pair::Pair`, [`T`, `Int32`]),
// `Int32` -> (`Int32`, []). Nullopt for a spelling that is not
// a plain head application (`fn(T) -> T`, a tuple spelling).
struct TypeHead {
    std::string base;
    std::vector<std::string> args;
};

std::optional<TypeHead> parse_type_head(const std::string& type) {
    const std::string normalized = normalize_direct_type(type);
    const std::size_t bracket = normalized.find('[');
    if (bracket == std::string::npos) {
        if (normalized.find_first_of("(),") != std::string::npos) {
            return std::nullopt;
        }
        return TypeHead{normalized, {}};
    }
    if (normalized.back() != ']') {
        return std::nullopt;
    }
    TypeHead head;
    head.base = normalized.substr(0, bracket);
    const std::string inner =
        normalized.substr(bracket + 1, normalized.size() - bracket - 2);
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const char c = inner[i];
        if (c == '[' || c == '(') {
            ++depth;
        } else if (c == ']' || c == ')') {
            --depth;
        } else if (c == ',' && depth == 0) {
            head.args.push_back(normalize_direct_type(
                inner.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (depth != 0) {
        return std::nullopt;
    }
    head.args.push_back(normalize_direct_type(inner.substr(start)));
    return head;
}

std::string strip_ref_prefix(const std::string& type) {
    std::string normalized = normalize_direct_type(type);
    while (is_direct_ref_type(normalized)) {
        normalized = normalize_direct_type(strip_direct_ref(normalized));
    }
    return normalized;
}

std::string base_tail(const std::string& base) {
    const std::size_t pos = base.rfind("::");
    return pos == std::string::npos ? base : base.substr(pos + 2);
}

// Unify a generic-impl `self` type pattern (`ref Pair[T, Int32]`)
// with the concrete receiver type (`Pair[Bool, Int32]`, possibly
// behind a borrow), binding each type parameter. A fixed
// argument must match exactly; a nested application
// (`Box[Vec[T]]`) unifies recursively. False when the receiver
// is not an instantiation of the pattern.
bool unify_self_pattern(
    const std::string& pattern, const std::string& concrete,
    const std::set<std::string>& params, Substitution& subst) {
    const std::string pattern_type = strip_ref_prefix(pattern);
    const std::string concrete_type = strip_ref_prefix(concrete);
    if (params.contains(pattern_type)) {
        const auto existing = subst.find(pattern_type);
        if (existing != subst.end()) {
            return existing->second == concrete_type;
        }
        subst[pattern_type] = concrete_type;
        return true;
    }
    const auto pattern_head = parse_type_head(pattern_type);
    const auto concrete_head = parse_type_head(concrete_type);
    if (!pattern_head.has_value() || !concrete_head.has_value()) {
        return pattern_type == concrete_type;
    }
    if (base_tail(pattern_head->base) != base_tail(concrete_head->base)) {
        return false;
    }
    // Both qualified and different modules: different types that
    // happen to share a tail name.
    if (pattern_head->base.find("::") != std::string::npos &&
        concrete_head->base.find("::") != std::string::npos &&
        pattern_head->base != concrete_head->base) {
        return false;
    }
    if (pattern_head->args.size() != concrete_head->args.size()) {
        return false;
    }
    for (std::size_t i = 0; i < pattern_head->args.size(); ++i) {
        if (!unify_self_pattern(
                pattern_head->args[i], concrete_head->args[i], params, subst)) {
            return false;
        }
    }
    return true;
}

struct Monomorphizer {
    const LirProgram& input;
    // Shape/choice index for admission's type resolution (pass
    // kinds and type-argument admissibility), collected with the
    // same identity discipline admission uses.
    DirectProgram types;
    // Every method-shaped function (`Box.label`), generic-impl
    // template or concrete, for receiver-based resolution of a
    // `Generic.method` call.
    std::vector<const LirFunction*> methods;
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
                    if (fn->name.find('.') != std::string::npos) {
                        methods.push_back(fn);
                    }
                    if (!fn->typeParams.empty()) {
                        templates_by_symbol[fn->linkage.symbol] = fn;
                        template_module[fn->linkage.symbol] = m;
                        if (templates_by_name.contains(fn->name)) {
                            templates_by_name[fn->name] = nullptr;
                        } else {
                            templates_by_name[fn->name] = fn;
                        }
                    }
                } else if (const auto* shape = std::get_if<LirShape>(&decl)) {
                    if (!shape->linkage.symbol.empty()) {
                        types.shapes_by_symbol.emplace(
                            shape->linkage.symbol, shape);
                    }
                    if (types.shapes_by_name.contains(shape->name)) {
                        types.shapes_by_name[shape->name] = nullptr;
                    } else {
                        types.shapes_by_name[shape->name] = shape;
                    }
                } else if (const auto* choice = std::get_if<LirChoice>(&decl)) {
                    if (!choice->linkage.symbol.empty()) {
                        types.choices_by_symbol.emplace(
                            choice->linkage.symbol, choice);
                    }
                    const auto existing = types.choices_by_name.find(choice->name);
                    if (existing != types.choices_by_name.end() &&
                        existing->second != nullptr &&
                        is_synthetic_builtin_choice(*existing->second) &&
                        is_synthetic_builtin_choice(*choice)) {
                        continue;
                    }
                    if (existing != types.choices_by_name.end()) {
                        existing->second = nullptr;
                    } else {
                        types.choices_by_name[choice->name] = choice;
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

    // Instantiate one template at one substitution, returning
    // the copy's (name, symbol). Deduplicated by template symbol
    // + type arguments in declaration order; the copy's own
    // generic calls are rewritten recursively before it is
    // emitted, and plain recursion reuses its own copy. Bounds
    // need no backend check: the frontend proved satisfaction at
    // the call site and checked the body against them at the
    // definition; a bound method call in the body resolves (or
    // rejects by name) when the copy is rewritten.
    std::pair<std::string, std::string> instantiate_template(
        LirFunction& caller, LirCallInst& call,
        const LirFunction* templ, const Substitution& subst) {
        for (const std::string& param : templ->typeParams) {
            if (!subst.contains(param)) {
                reject_staged(caller, call,
                    "an instantiation that does not determine type "
                    "parameter '" + param + "'",
                    "call a concrete function or method today.");
            }
        }
        // Key and mangled suffix follow parameter declaration
        // order, so one instantiation set is one identity.
        std::string key = templ->linkage.symbol;
        std::string suffix = "$mono$";
        for (const std::string& param : templ->typeParams) {
            key += "\n" + subst.at(param);
            if (suffix.size() > 6) {
                suffix += "$";
            }
            suffix += encode_type_arg(subst.at(param));
        }

        const auto existing = instantiations.find(key);
        if (existing != instantiations.end()) {
            return {instantiation_names[key], existing->second};
        }
        if (emitted_count >= kMaxInstantiations) {
            reject_staged(caller, call,
                "more than " + std::to_string(kMaxInstantiations) +
                    " distinct instantiations (polymorphic "
                    "recursion expands without bound)",
                "make the recursion concrete at one type today.");
        }
        // Resolution checks run after dedupe and the cap, so
        // polymorphic recursion (`f[T]` calling `f[Vec[T]]`)
        // rejects by the cap that actually stops it instead of
        // by a deeply nested type argument failing to resolve.
        for (const std::string& param : templ->typeParams) {
            if (!type_resolves_natively(types, subst.at(param))) {
                reject_staged(caller, call,
                    "type argument '" + subst.at(param) +
                        "' (only concrete type arguments that resolve "
                        "natively lower in this slice; Float128, view, "
                        "and raw type arguments are staged)",
                    "instantiate it with a concrete native type, or "
                    "write the concrete function by hand today.");
            }
        }
        // A signature type mentioning a parameter must resolve
        // natively after substitution, so its ABI pass kind is
        // known exactly; nested generic types (`Vec[T]`,
        // `Maybe[T]`, `ref Box[T]`) are admitted on that basis.
        const auto require_signature = [&](const std::string& type,
                                           const char* role) {
            if (!mentions_param(type, subst)) {
                return;
            }
            const std::string substituted = substitute_type(type, subst);
            if (!substituted_pass_kind(types, substituted).has_value()) {
                reject_staged(caller, call,
                    std::string("the ") + role + " type '" + type +
                        "' instantiated as '" + substituted +
                        "' (it does not resolve natively in this slice)",
                    "write the concrete function by hand today.");
            }
        };
        for (const LirParam& param : templ->params) {
            require_signature(param.type, "parameter");
        }
        require_signature(templ->returnType, "return");

        const std::string symbol = templ->linkage.symbol + suffix;
        const std::string name = templ->name + suffix;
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
        // A contract generic-impl method copy keeps its contract
        // provenance, exactly like a hand-written concrete
        // contract method; admission reads it the same way.
        copy.linkage.symbol = symbol;
        copy.linkage.linkage = LinkageKind::Internal;
        for (LirParam& param : copy.params) {
            const bool mentions = mentions_param(param.type, subst);
            param.type = substitute_type(param.type, subst);
            if (mentions) {
                param.passKind = *substituted_pass_kind(types, param.type);
            }
        }
        const bool return_mentions = mentions_param(copy.returnType, subst);
        copy.returnType = substitute_type(copy.returnType, subst);
        if (return_mentions) {
            copy.returnPassKind =
                *substituted_pass_kind(types, copy.returnType);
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
                const auto* inner = std::get_if<LirCallInst>(&inst);
                if (inner == nullptr) {
                    continue;
                }
                const std::string tag = inner->builtinTag.value_or("");
                if (tag != "Closure.create" &&
                    tag != "Closure.create_move") {
                    continue;
                }
                bool mentions = mentions_param(inner->type, subst);
                for (const LirValue& arg : inner->args) {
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
        // the substituted type arguments and receiver types.
        rewrite_body(copy, subst);
        emitted[template_module[templ->linkage.symbol]].push_back(std::move(copy));
        return {name, symbol};
    }

    static void finish_direct_call(
        LirCallInst& call, const std::string& name,
        const std::string& symbol) {
        call.callee = name;
        call.calleeSymbol = symbol;
        call.builtinTag.reset();
        call.kind = LirCallKind::Direct;
        call.safety = LirSafetyTag::None;
        call.hook.clear();
        call.typeArgs.clear();
    }

    // Generic free-function call: substitution from the call's
    // type arguments (scalar, owned, aggregate, or text).
    void instantiate_call(LirFunction& caller, LirCallInst& call) {
        const LirFunction* templ = resolve_template(call);
        if (templ == nullptr) {
            reject_staged(caller, call,
                "a generic call whose template does not resolve",
                "call a concrete function today.");
        }
        if (call.typeArgs.size() != templ->typeParams.size()) {
            reject_staged(caller, call,
                "a generic call without one type argument per parameter",
                "call a concrete function today.");
        }
        Substitution subst;
        for (std::size_t i = 0; i < templ->typeParams.size(); ++i) {
            subst[templ->typeParams[i]] =
                normalize_direct_type(call.typeArgs[i]);
        }
        const auto [name, symbol] =
            instantiate_template(caller, call, templ, subst);
        finish_direct_call(call, name, symbol);
        call.contractName.clear();
    }

    // Generic method call: a method of a generic `implements`
    // block on a concrete receiver, or a bound contract method
    // whose receiver type is concrete after substitution. The
    // implementation is resolved by receiver type + member +
    // contract + arity (exact symbol first when the receiver
    // type is module-qualified), the substitution is unified
    // from the `self` pattern so a fixed impl argument
    // (`Pair[T, Int32]`) binds only its parameters, and the call
    // becomes the direct call a hand-written concrete method
    // call already is, receiver as first argument. A concrete
    // implementation (the bound case) needs no copy.
    void instantiate_method_call(LirFunction& caller, LirCallInst& call) {
        if (!call.builtinReceiver.has_value()) {
            reject_staged(caller, call,
                "a generic method call without a receiver value",
                "call a concrete method today.");
        }
        const LirValue receiver = *call.builtinReceiver;
        const std::string member = tail_segment(call.callee);
        const std::string receiver_type = strip_ref_prefix(receiver.type);
        const auto head = parse_type_head(receiver_type);
        const std::string base = head.has_value() ? head->base : receiver_type;
        const std::string wanted_name = base_tail(base) + "." + member;
        const std::string wanted_symbol = base + "." + member;

        std::vector<const LirFunction*> candidates;
        for (const LirFunction* fn : methods) {
            if (fn->name == wanted_name &&
                fn->contractName == call.contractName &&
                fn->params.size() == call.args.size() + 1) {
                candidates.push_back(fn);
            }
        }
        const LirFunction* chosen = nullptr;
        for (const LirFunction* fn : candidates) {
            if (fn->linkage.symbol == wanted_symbol) {
                if (chosen != nullptr) {
                    chosen = nullptr;
                    break;
                }
                chosen = fn;
            }
        }
        if (chosen == nullptr && candidates.size() == 1) {
            // One implementation in the whole program (an orphan
            // impl in the contract's module carries that module's
            // symbol, not the receiver type's).
            chosen = candidates.front();
        }
        if (chosen == nullptr) {
            reject_staged(caller, call,
                candidates.empty()
                    ? "generic method '" + member + "' on receiver type '" +
                          receiver.type +
                          "' (no concrete or generic-impl implementation "
                          "resolves natively; builtin and derived contract "
                          "methods keep their own staged lowering)"
                    : "generic method '" + member + "' on receiver type '" +
                          receiver.type +
                          "' (the implementation is ambiguous across "
                          "modules)",
                "call a concrete method today, or read the field "
                "directly.");
        }

        std::string name = chosen->name;
        std::string symbol = chosen->linkage.symbol;
        if (!chosen->typeParams.empty()) {
            const std::set<std::string> params(
                chosen->typeParams.begin(), chosen->typeParams.end());
            Substitution subst;
            if (chosen->params.empty() ||
                !unify_self_pattern(
                    chosen->params.front().type, receiver.type, params,
                    subst)) {
                reject_staged(caller, call,
                    "generic method '" + member + "' on receiver type '" +
                        receiver.type +
                        "' (the receiver is not an instantiation of the "
                        "implementation's `self` type)",
                    "call a concrete method today.");
            }
            const auto instantiated =
                instantiate_template(caller, call, chosen, subst);
            name = instantiated.first;
            symbol = instantiated.second;
        }
        call.args.insert(call.args.begin(), receiver);
        call.builtinReceiver.reset();
        finish_direct_call(call, name, symbol);
        // contractName stays: a concrete contract method call
        // carries it into admission unchanged.
    }

    // A `Show.show` / `FString.format` rendering dispatches to a
    // hand-written `Show` method for a field, payload, container
    // element, interpolation, or bound-generic receiver type. A
    // concrete implementation already stays in the program; a
    // generic one (`implements Wrap[T] with Show`) is a template
    // the drop below would erase, so instantiate it here at the
    // concrete type the rendering names, walking derived
    // fields/payloads, tuples, containers (Vec/Array/Span/Range
    // elements), and builtin Maybe/Result/ArenaError the same
    // way admission's Show predicate recurses. A manual type is
    // a leaf (its body is rewritten on its own), a
    // Set/Map/Queue/view type stays admission's named blocker,
    // and overlap/orphan were frontend errors, so at most one
    // implementation unifies with a well-formed type.
    void ensure_manual_show(
        LirFunction& caller, LirCallInst& call,
        const std::string& type_text, std::set<std::string>& active) {
        const std::string target = strip_ref_prefix(type_text);
        if (target == "Bool" || target == "Char" ||
            target == "Float32" || target == "Float64" ||
            target == "Str" || target == "String" ||
            target == "Unit" || is_scalar_spelling(target)) {
            return;
        }
        if (!active.insert(target).second) {
            return;
        }
        const auto head = parse_type_head(target);
        if (head.has_value()) {
            const std::string wanted_name =
                base_tail(head->base) + ".show";
            const std::string wanted_symbol = head->base + ".show";
            const LirFunction* chosen = nullptr;
            Substitution chosen_subst;
            bool ambiguous = false;
            for (const LirFunction* fn : methods) {
                if (fn->name != wanted_name ||
                    fn->contractName != "Show" ||
                    fn->params.size() != 1) {
                    continue;
                }
                const std::set<std::string> params(
                    fn->typeParams.begin(), fn->typeParams.end());
                Substitution subst;
                if (!unify_self_pattern(
                        fn->params.front().type, target, params, subst)) {
                    continue;
                }
                if (fn->linkage.symbol == wanted_symbol) {
                    if (chosen != nullptr &&
                        chosen->linkage.symbol == wanted_symbol) {
                        ambiguous = true;
                    } else {
                        chosen = fn;
                        chosen_subst = subst;
                        ambiguous = false;
                    }
                } else if (chosen == nullptr) {
                    chosen = fn;
                    chosen_subst = subst;
                } else if (chosen->linkage.symbol != wanted_symbol) {
                    ambiguous = true;
                }
            }
            if (ambiguous) {
                reject_staged(caller, call,
                    "hand-written Show dispatch for type '" + target +
                        "' (the implementation is ambiguous across "
                        "modules)",
                    "call `show()` on the value directly today.");
            }
            if (chosen != nullptr) {
                if (!chosen->typeParams.empty()) {
                    instantiate_template(caller, call, chosen, chosen_subst);
                }
                active.erase(target);
                return;
            }
        }
        const auto resolved = resolve_direct_type(types, target);
        if (resolved.has_value()) {
            if (resolved->kind == DirectTypeKind::Vec ||
                resolved->kind == DirectTypeKind::Array ||
                resolved->kind == DirectTypeKind::Span ||
                resolved->kind == DirectTypeKind::Range) {
                ensure_manual_show(
                    caller, call, resolved->element_type, active);
            } else if (resolved->kind == DirectTypeKind::Tuple) {
                for (const DirectFieldInfo& field : resolved->fields) {
                    ensure_manual_show(caller, call, field.type, active);
                }
            } else if (resolved->kind == DirectTypeKind::Shape) {
                const LirShape* shape =
                    find_direct_shape(types, type_base_name(target));
                if (shape != nullptr && !shape->isViewShape &&
                    std::find(shape->derivedContracts.begin(),
                              shape->derivedContracts.end(),
                              "Show") != shape->derivedContracts.end()) {
                    for (const DirectFieldInfo& field : resolved->fields) {
                        ensure_manual_show(caller, call, field.type, active);
                    }
                }
            } else if (resolved->kind == DirectTypeKind::Choice) {
                const std::string base = type_base_name(target);
                const bool builtin_choice = base == "Maybe" ||
                    base == "Result" || base == "ArenaError";
                const LirChoice* choice = builtin_choice
                    ? nullptr
                    : find_direct_choice(types, base);
                if (builtin_choice ||
                    (choice != nullptr &&
                     std::find(choice->derivedContracts.begin(),
                               choice->derivedContracts.end(),
                               "Show") != choice->derivedContracts.end())) {
                    for (const DirectCaseInfo& item : resolved->cases) {
                        for (const std::string& payload :
                             item.payload_types) {
                            ensure_manual_show(
                                caller, call, payload, active);
                        }
                    }
                }
            }
        }
        active.erase(target);
    }

    // Rewrite every generic call in one concrete body. `subst`
    // is the enclosing instantiation's substitution (empty for a
    // hand-written function); the body's type spellings were
    // already substituted, so nested calls resolve concretely.
    void rewrite_body(LirFunction& function, const Substitution& subst) {
        (void)subst;
        for (LirBlock& block : function.blocks) {
            for (LirInst& inst : block.insts) {
                auto* call = std::get_if<LirCallInst>(&inst);
                if (call == nullptr) {
                    continue;
                }
                const std::string tag = call->builtinTag.value_or("");
                if (tag == "Generic.call") {
                    instantiate_call(function, *call);
                } else if (tag == "Generic.method") {
                    instantiate_method_call(function, *call);
                } else if (tag == "Show.show" &&
                           call->builtinReceiver.has_value()) {
                    std::set<std::string> active;
                    ensure_manual_show(
                        function, *call, call->builtinReceiver->type,
                        active);
                } else if (tag == "FString.format") {
                    for (const LirValue& arg : call->args) {
                        std::set<std::string> active;
                        ensure_manual_show(function, *call, arg.type, active);
                    }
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
