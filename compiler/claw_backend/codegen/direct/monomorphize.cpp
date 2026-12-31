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

// Contract identity, mirroring sema's sameContract: the
// defining-module identity decides when both sides carry one,
// so an import alias (`Runner as Handler`) resolves to the same
// implementation the closure-escape summary resolved, and a
// same-spelled contract from another module does not. The
// spelling is only the fallback for a side with no identity.
bool same_contract(const std::string& left_name,
                   const std::string& left_identity,
                   const std::string& right_name,
                   const std::string& right_identity) {
    if (!left_identity.empty() && !right_identity.empty()) {
        return left_identity == right_identity;
    }
    return left_name == right_name;
}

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

// The subset of substitution parameters a type spelling (or a
// callee spelled `T` / `T.method`) actually mentions, using the
// same whole-token, unqualified rule as substitute_type. A
// closure copy is keyed by only the parameters it mentions, so
// instantiations that differ in an unmentioned parameter share
// one outlined copy.
void collect_mentioned_params(
    const std::string& text, const Substitution& subst,
    std::set<std::string>& mentioned) {
    std::size_t i = 0;
    while (i < text.size()) {
        if (std::isalpha(static_cast<unsigned char>(text[i])) != 0 ||
            text[i] == '_') {
            std::size_t j = i;
            while (j < text.size() && is_ident_char(text[j])) {
                ++j;
            }
            const std::string token = text.substr(i, j - i);
            const bool qualified =
                i >= 2 && text[i - 1] == ':' && text[i - 2] == ':';
            if (!qualified && subst.contains(token)) {
                mentioned.insert(token);
            }
            i = j;
        } else {
            ++i;
        }
    }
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

// Every type spelling substitute_inst would rewrite, collected
// instead: a closure whose signature and captures are concrete
// can still mention a parameter only in its body (`T.default()`,
// a drop of `T`, a bound call on a `T` temporary), and that
// mention is what makes its outlined copy per-instantiation.
void collect_inst_mentioned_params(
    const LirInst& inst, const Substitution& subst,
    std::set<std::string>& mentioned) {
    const auto from_value = [&](const LirValue& value) {
        collect_mentioned_params(value.type, subst, mentioned);
    };
    std::visit(Overloaded{
        [&](const LirObjectInst& v) {
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirPhiInst& v) {
            collect_mentioned_params(v.type, subst, mentioned);
            for (const auto& input : v.inputs) from_value(input.value);
        },
        [&](const LirBoundsCheckInst& v) {
            if (v.receiver) from_value(*v.receiver);
            for (const auto& arg : v.args) from_value(arg);
        },
        [&](const LirStoreInst& v) { from_value(v.value); },
        [&](const LirStoreFieldInst& v) {
            from_value(v.object);
            from_value(v.value);
        },
        [&](const LirReturnInst& v) { from_value(v.value); },
        [&](const LirDiscardInst& v) { from_value(v.value); },
        [&](const LirDropInst& v) {
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirDropFlagInst&) {},
        [&](const LirBranchInst& v) { from_value(v.condition); },
        [&](const LirGotoInst&) {},
        [&](const LirIterNextInst& v) {
            collect_mentioned_params(v.itemType, subst, mentioned);
            from_value(v.iterable);
        },
        [&](const LirScanInitInst& v) {
            collect_mentioned_params(v.itemType, subst, mentioned);
            from_value(v.iterable);
        },
        [&](const LirSwitchInst& v) { from_value(v.value); },
        [&](const LirTryInst& v) { from_value(v.value); },
        [&](const LirChoiceMakeInst& v) {
            collect_mentioned_params(v.type, subst, mentioned);
            for (const auto& payload : v.payloads) from_value(payload);
        },
        [&](const LirBreakInst&) {},
        [&](const LirContinueInst&) {},
        [&](const LirCallInst& v) {
            collect_mentioned_params(v.callee, subst, mentioned);
            for (const auto& arg : v.args) from_value(arg);
            collect_mentioned_params(v.type, subst, mentioned);
            if (v.builtinReceiver) from_value(*v.builtinReceiver);
            for (const auto& arg : v.typeArgs) {
                collect_mentioned_params(arg, subst, mentioned);
            }
        },
        [&](const LirFieldInst& v) {
            from_value(v.object);
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirIndexInst& v) {
            from_value(v.object);
            from_value(v.index);
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirStrRangeViewInst& v) {
            from_value(v.receiver);
            from_value(v.range);
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirStoreIndexInst& v) {
            from_value(v.object);
            from_value(v.index);
            from_value(v.value);
        },
        [&](const LirUnaryInst& v) {
            from_value(v.operand);
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirBinaryInst& v) {
            from_value(v.left);
            from_value(v.right);
            collect_mentioned_params(v.type, subst, mentioned);
        },
        [&](const LirDefectInst&) {},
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
    // Outlined closure bodies (`closure#N`), indexed the same
    // way, so a closure created inside a generic template can
    // be instantiated per concrete type argument alongside it.
    std::map<std::string, const LirFunction*> closures_by_symbol;
    std::map<std::string, const LirFunction*> closures_by_name;
    std::map<std::string, std::size_t> closure_module;
    // (outlined symbol, mentioned type arguments) -> copy.
    std::map<std::string, std::pair<std::string, std::string>>
        closure_instantiations;
    std::set<std::string> existing_symbols;
    // (template symbol, type arguments) -> instantiation symbol.
    std::map<std::string, std::string> instantiations;
    std::map<std::string, std::string> instantiation_names;
    // Instantiated bodies, appended to the template's module.
    // Closure copies append after template copies, mirroring
    // the frontend outlining order (creator first, outlined
    // body last), so admission names a staged capture at its
    // creation site instead of inside the outlined body.
    std::map<std::size_t, std::vector<LirFunction>> emitted;
    std::map<std::size_t, std::vector<LirFunction>> emitted_closures;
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
                    if (fn->name.starts_with("closure#")) {
                        closures_by_symbol[fn->linkage.symbol] = fn;
                        closure_module[fn->linkage.symbol] = m;
                        if (closures_by_name.contains(fn->name)) {
                            closures_by_name[fn->name] = nullptr;
                        } else {
                            closures_by_name[fn->name] = fn;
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

    const LirFunction* resolve_closure(const LirCallInst& call) const {
        if (!call.calleeSymbol.empty()) {
            const auto found = closures_by_symbol.find(call.calleeSymbol);
            if (found != closures_by_symbol.end()) {
                return found->second;
            }
        }
        const auto found = closures_by_name.find(call.callee);
        return found != closures_by_name.end() ? found->second : nullptr;
    }

    // Parameters an outlined closure mentions in its signature
    // or body, transitively through closures it creates: an
    // outer closure with a concrete signature whose inner
    // closure mentions `T` still needs a per-instantiation
    // copy, or the inner body would keep the parameter type.
    void collect_closure_mentioned(
        const LirFunction& outlined, const Substitution& subst,
        std::set<std::string>& mentioned,
        std::set<std::string>& visited) const {
        if (!visited.insert(outlined.linkage.symbol).second) {
            return;
        }
        for (const LirParam& param : outlined.params) {
            collect_mentioned_params(param.type, subst, mentioned);
        }
        collect_mentioned_params(outlined.returnType, subst, mentioned);
        for (const LirBlock& block : outlined.blocks) {
            for (const LirInst& inst : block.insts) {
                collect_inst_mentioned_params(inst, subst, mentioned);
                const auto* call = std::get_if<LirCallInst>(&inst);
                if (call == nullptr) {
                    continue;
                }
                const std::string tag = call->builtinTag.value_or("");
                if (tag != "Closure.create" &&
                    tag != "Closure.create_move") {
                    continue;
                }
                if (const LirFunction* inner = resolve_closure(*call)) {
                    collect_closure_mentioned(
                        *inner, subst, mentioned, visited);
                }
            }
        }
    }

    // Instantiate one outlined closure body at one substitution,
    // returning the copy's (name, symbol). The copy keeps the
    // `closure#N` name prefix admission requires, with the same
    // mangled suffix discipline as a template copy, and is
    // keyed by only the parameters it mentions. Capture pass
    // kinds mirror the frontend outlining rule (a mutated
    // capture arrives as `ref mut` into its environment slot, a
    // scalar capture by value, anything else direct from the
    // environment); closure-parameter and return pass kinds are
    // recomputed like a template signature. Nested closures
    // instantiate recursively and generic calls in the body
    // resolve against the substituted types, so the copy goes
    // through the exact admission/builder path a hand-written
    // concrete closure takes -- including its named rejections
    // (a `ref T` carrier capture, an owned signature at an
    // owned type argument).
    std::pair<std::string, std::string> instantiate_closure(
        const LirFunction& caller, const LirCallInst& call,
        const LirFunction* outlined, const Substitution& subst,
        const std::set<std::string>& mentioned) {
        std::string key = outlined->linkage.symbol;
        std::string suffix = "$mono$";
        for (const std::string& param : mentioned) {
            key += "\n" + subst.at(param);
            if (suffix.size() > 6) {
                suffix += "$";
            }
            suffix += encode_type_arg(subst.at(param));
        }
        const auto existing = closure_instantiations.find(key);
        if (existing != closure_instantiations.end()) {
            return existing->second;
        }
        if (emitted_count >= kMaxInstantiations) {
            reject_staged(caller, call,
                "more than " + std::to_string(kMaxInstantiations) +
                    " distinct instantiations (polymorphic "
                    "recursion expands without bound)",
                "make the recursion concrete at one type today.");
        }
        const std::string symbol = outlined->linkage.symbol + suffix;
        const std::string name = outlined->name + suffix;
        if (existing_symbols.contains(symbol)) {
            reject_staged(caller, call,
                "an instantiation symbol that collides with '" +
                    symbol + "'",
                "rename the generic function today.");
        }
        existing_symbols.insert(symbol);
        // Register before rewriting the body so a generic call
        // inside the closure that instantiates the enclosing
        // template again dedupes onto this same copy.
        closure_instantiations[key] = {name, symbol};
        ++emitted_count;

        const std::size_t capture_count = call.args.size();
        LirFunction copy = *outlined;
        copy.name = name;
        copy.typeParams.clear();
        copy.bounds.clear();
        copy.linkage.symbol = symbol;
        copy.linkage.linkage = LinkageKind::Internal;
        // Nested closures first, while their creation sites
        // still spell the parameter types mention detection
        // reads; substitution below then rewrites every type
        // spelling in this body, nested creation sites included.
        instantiate_closures_in_body(copy, subst);
        for (std::size_t i = 0; i < copy.params.size(); ++i) {
            LirParam& param = copy.params[i];
            const bool mentions = mentions_param(param.type, subst);
            param.type = substitute_type(param.type, subst);
            if (!mentions) {
                continue;
            }
            if (i < capture_count) {
                // The mutated flag, not the `ref mut` spelling:
                // a carrier capture instantiated at `ref mut T`
                // is a read-only pointee snapshot arriving
                // direct from the environment, exactly like its
                // concrete spelling; only a mutated capture
                // receives the slot address.
                param.passKind = param.mutatedCapture
                    ? AbiPassKind::Borrow
                    : is_scalar_spelling(param.type)
                          ? AbiPassKind::Scalar
                          : AbiPassKind::Direct;
            } else if (
                const auto kind =
                    substituted_pass_kind(types, param.type)) {
                param.passKind = *kind;
            }
        }
        const bool return_mentions =
            mentions_param(copy.returnType, subst);
        copy.returnType = substitute_type(copy.returnType, subst);
        if (return_mentions) {
            if (const auto kind =
                    substituted_pass_kind(types, copy.returnType)) {
                copy.returnPassKind = *kind;
            }
        }
        for (LirBlock& block : copy.blocks) {
            for (LirInst& inst : block.insts) {
                substitute_inst(inst, subst);
            }
        }
        rewrite_body(copy, subst);
        emitted_closures[closure_module[outlined->linkage.symbol]]
            .push_back(std::move(copy));
        return {name, symbol};
    }

    // Rewrite every closure creation in one body whose outlined
    // closure mentions a substitution parameter to its
    // per-instantiation copy. A closure mentioning none is
    // concrete already and stays shared. Runs before the body's
    // own type substitution, while creation sites still spell
    // the parameter types.
    void instantiate_closures_in_body(
        LirFunction& function, const Substitution& subst) {
        if (subst.empty()) {
            return;
        }
        for (LirBlock& block : function.blocks) {
            for (LirInst& inst : block.insts) {
                auto* call = std::get_if<LirCallInst>(&inst);
                if (call == nullptr) {
                    continue;
                }
                const std::string tag = call->builtinTag.value_or("");
                if (tag != "Closure.create" &&
                    tag != "Closure.create_move") {
                    continue;
                }
                const LirFunction* outlined = resolve_closure(*call);
                if (outlined == nullptr) {
                    continue; // admission names it
                }
                std::set<std::string> mentioned;
                collect_mentioned_params(call->type, subst, mentioned);
                for (const LirValue& arg : call->args) {
                    collect_mentioned_params(arg.type, subst, mentioned);
                }
                std::set<std::string> visited;
                collect_closure_mentioned(
                    *outlined, subst, mentioned, visited);
                if (mentioned.empty()) {
                    continue;
                }
                const auto [name, symbol] = instantiate_closure(
                    function, *call, outlined, subst, mentioned);
                call->callee = name;
                call->calleeSymbol = symbol;
            }
        }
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
                const bool fn_type =
                    substituted.find("fn(") != std::string::npos;
                reject_staged(caller, call,
                    std::string("the ") + role + " type '" + type +
                        "' instantiated as '" + substituted +
                        (fn_type
                             ? "' (a closure signature type does not "
                               "resolve natively in this slice; "
                               "Float128 and raw handles are staged)"
                             : "' (it does not resolve natively in "
                               "this slice)"),
                    fn_type
                        ? "instantiate it at a natively resolved "
                          "type, or use a named `fn` today."
                        : "write the concrete function by hand today.");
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
        // A closure mentioning a parameter -- in its
        // captures, its signature, or only its body -- gets
        // its own outlined copy per instantiation, before
        // substitution erases the mention. A closure
        // mentioning none is concrete already and lowers
        // as-is, shared between instantiations.
        instantiate_closures_in_body(copy, subst);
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
        call.contractIdentity.clear();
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
                same_contract(fn->contractName, fn->contractIdentity,
                              call.contractName,
                              call.contractIdentity) &&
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

    // Every concrete type a Show rendering of `type` recurses
    // through: container elements, tuple/shape fields, and
    // choice payloads, each once (a recursive type cycles
    // through Vec, so the visited set is what terminates).
    void collect_show_types(
        const std::string& type, std::set<std::string>& visited,
        std::vector<std::string>& out) const {
        const std::string target = strip_ref_prefix(type);
        if (!visited.insert(target).second) {
            return;
        }
        out.push_back(target);
        const auto resolved = resolve_direct_type(types, target);
        if (!resolved.has_value()) {
            return;
        }
        switch (resolved->kind) {
        case DirectTypeKind::Anchor:
        case DirectTypeKind::Vec:
        case DirectTypeKind::Array:
        case DirectTypeKind::Span:
        case DirectTypeKind::Range:
            collect_show_types(resolved->element_type, visited, out);
            break;
        case DirectTypeKind::Tuple:
        case DirectTypeKind::Shape:
            for (const DirectFieldInfo& field : resolved->fields) {
                collect_show_types(field.type, visited, out);
            }
            break;
        case DirectTypeKind::Choice:
            for (const DirectCaseInfo& item : resolved->cases) {
                for (const std::string& payload : item.payload_types) {
                    collect_show_types(payload, visited, out);
                }
            }
            break;
        default:
            break;
        }
    }

    // A hand-written generic `implements Wrap[T] with Show`
    // reached only through a derived field/payload, a container
    // element, an f-string, or a `T: Show` bound instantiation
    // has no direct call to instantiate it: the rendering
    // dispatch (builder_show.cpp) calls the concrete copy, so
    // emit that copy here, deduplicated with any direct call.
    // An ambiguous or undetermined match emits nothing and
    // stays rejected by name at admission.
    void instantiate_handwritten_show(
        LirFunction& caller, LirCallInst& call, const std::string& type) {
        std::set<std::string> visited;
        std::vector<std::string> candidates;
        collect_show_types(type, visited, candidates);
        for (const std::string& candidate : candidates) {
            const auto candidate_head = parse_type_head(candidate);
            if (!candidate_head.has_value()) {
                continue;
            }
            const LirFunction* chosen = nullptr;
            Substitution chosen_subst;
            bool ambiguous = false;
            for (const LirFunction* fn : methods) {
                if (fn->typeParams.empty() || fn->contractName != "Show" ||
                    fn->params.size() != 1 ||
                    normalize_direct_type(fn->returnType) != "String" ||
                    tail_segment(fn->name) != "show") {
                    continue;
                }
                const std::set<std::string> params(
                    fn->typeParams.begin(), fn->typeParams.end());
                const auto pattern_head = parse_type_head(
                    strip_ref_prefix(fn->params.front().type));
                if (!pattern_head.has_value() ||
                    params.contains(pattern_head->base) ||
                    base_tail(pattern_head->base) !=
                        base_tail(candidate_head->base)) {
                    continue;
                }
                Substitution subst;
                if (!unify_self_pattern(
                        fn->params.front().type, candidate, params, subst) ||
                    subst.size() != fn->typeParams.size()) {
                    continue;
                }
                if (chosen != nullptr && chosen != fn) {
                    ambiguous = true;
                    break;
                }
                chosen = fn;
                chosen_subst = subst;
            }
            if (chosen != nullptr && !ambiguous) {
                instantiate_template(caller, call, chosen, chosen_subst);
            }
        }
    }

    // Every concrete type a drop of `type` recurses through:
    // container elements/pairs, tuple/shape fields, and choice
    // payloads, each once (a recursive type cycles through a
    // heap indirection, so the visited set terminates).
    void collect_drop_types(
        const std::string& type, std::set<std::string>& visited,
        std::vector<std::string>& out) const {
        const std::string target = strip_ref_prefix(type);
        if (!visited.insert(target).second) {
            return;
        }
        out.push_back(target);
        const auto resolved = resolve_direct_type(types, target);
        if (!resolved.has_value()) {
            return;
        }
        switch (resolved->kind) {
        case DirectTypeKind::Anchor:
        case DirectTypeKind::Arena:
        case DirectTypeKind::Pool:
        case DirectTypeKind::Vec:
        case DirectTypeKind::Set:
        case DirectTypeKind::Queue:
        case DirectTypeKind::Array:
            collect_drop_types(resolved->element_type, visited, out);
            break;
        case DirectTypeKind::Map:
            collect_drop_types(resolved->key_type, visited, out);
            collect_drop_types(resolved->value_type, visited, out);
            break;
        case DirectTypeKind::Tuple:
        case DirectTypeKind::Shape:
            for (const DirectFieldInfo& field : resolved->fields) {
                collect_drop_types(field.type, visited, out);
            }
            break;
        case DirectTypeKind::Choice:
            for (const DirectCaseInfo& item : resolved->cases) {
                for (const std::string& payload : item.payload_types) {
                    collect_drop_types(payload, visited, out);
                }
            }
            break;
        default:
            break;
        }
    }

    // A hand-written generic `implements Wrap[T] with Drop`
    // has no direct call to instantiate it: the drop glue
    // (builder_ownership.cpp) calls the concrete copy exactly
    // once per owned value, so emit that copy here for every
    // concrete type a scheduled drop, a discard, or a closure
    // capture can reach, deduplicated with any other seeding.
    // An ambiguous or undetermined match emits nothing and
    // stays rejected by name at admission.
    void instantiate_handwritten_drop(
        LirFunction& caller, LirCallInst& call, const std::string& type) {
        std::set<std::string> visited;
        std::vector<std::string> candidates;
        collect_drop_types(type, visited, candidates);
        for (const std::string& candidate : candidates) {
            const auto candidate_head = parse_type_head(candidate);
            if (!candidate_head.has_value()) {
                continue;
            }
            const LirFunction* chosen = nullptr;
            Substitution chosen_subst;
            bool ambiguous = false;
            for (const LirFunction* fn : methods) {
                const bool builtin_drop =
                    fn->contractIdentity == "builtin::Drop" ||
                    (fn->contractIdentity.empty() &&
                     fn->contractName == "Drop");
                if (fn->typeParams.empty() || !builtin_drop ||
                    fn->params.size() != 1 ||
                    normalize_direct_type(fn->returnType) != "Unit" ||
                    tail_segment(fn->name) != "drop") {
                    continue;
                }
                const std::set<std::string> params(
                    fn->typeParams.begin(), fn->typeParams.end());
                const auto pattern_head = parse_type_head(
                    strip_ref_prefix(fn->params.front().type));
                if (!pattern_head.has_value() ||
                    params.contains(pattern_head->base) ||
                    base_tail(pattern_head->base) !=
                        base_tail(candidate_head->base)) {
                    continue;
                }
                Substitution subst;
                if (!unify_self_pattern(
                        fn->params.front().type, candidate, params, subst) ||
                    subst.size() != fn->typeParams.size()) {
                    continue;
                }
                if (chosen != nullptr && chosen != fn) {
                    ambiguous = true;
                    break;
                }
                chosen = fn;
                chosen_subst = subst;
            }
            if (chosen != nullptr && !ambiguous) {
                instantiate_template(caller, call, chosen, chosen_subst);
            }
        }
    }

    // Every concrete type a derived Hash/Equal of `type`
    // recurses through: the type itself plus derived-shape
    // fields, each once. Containers and choices stop the walk
    // (their Hash/Equal is staged or hand-written whole), so a
    // generic impl nested inside one is never instantiated for
    // a contract that will not dispatch to it.
    void collect_hash_equal_types(
        const std::string& type, std::set<std::string>& visited,
        std::vector<std::string>& out) const {
        const std::string target = strip_ref_prefix(type);
        if (!visited.insert(target).second) {
            return;
        }
        out.push_back(target);
        const auto resolved = resolve_direct_type(types, target);
        if (!resolved.has_value() ||
            resolved->kind != DirectTypeKind::Shape) {
            return;
        }
        for (const DirectFieldInfo& field : resolved->fields) {
            collect_hash_equal_types(field.type, visited, out);
        }
    }

    // A hand-written generic `implements Wrap[T] with Hash` /
    // `with Equal` reached only through a Set/Map operation, a
    // derived field, or a `T: Hash` / `T: Equal` bound
    // instantiation has no direct call to instantiate it: the
    // search dispatch (builder_smq.cpp) calls the concrete
    // copy, so emit that copy here, deduplicated with any
    // direct call. An ambiguous or undetermined match emits
    // nothing and stays rejected by name at admission.
    void instantiate_handwritten_hash_equal(
        LirFunction& caller, LirCallInst& call, const std::string& type) {
        std::set<std::string> visited;
        std::vector<std::string> candidates;
        collect_hash_equal_types(type, visited, candidates);
        struct ContractShape {
            const char* contract;
            const char* member;
            std::size_t params;
            const char* return_type;
        };
        for (const ContractShape shape :
             {ContractShape{"Hash", "hash", 1, "UInt64"},
              ContractShape{"Equal", "equal", 2, "Bool"}}) {
            for (const std::string& candidate : candidates) {
                const auto candidate_head = parse_type_head(candidate);
                if (!candidate_head.has_value()) {
                    continue;
                }
                const LirFunction* chosen = nullptr;
                Substitution chosen_subst;
                bool ambiguous = false;
                for (const LirFunction* fn : methods) {
                    if (fn->typeParams.empty() ||
                        fn->contractName != shape.contract ||
                        fn->params.size() != shape.params ||
                        normalize_direct_type(fn->returnType) !=
                            shape.return_type ||
                        tail_segment(fn->name) != shape.member) {
                        continue;
                    }
                    const std::set<std::string> params(
                        fn->typeParams.begin(), fn->typeParams.end());
                    const auto pattern_head = parse_type_head(
                        strip_ref_prefix(fn->params.front().type));
                    if (!pattern_head.has_value() ||
                        params.contains(pattern_head->base) ||
                        base_tail(pattern_head->base) !=
                            base_tail(candidate_head->base)) {
                        continue;
                    }
                    Substitution subst;
                    if (!unify_self_pattern(
                            fn->params.front().type, candidate, params,
                            subst) ||
                        subst.size() != fn->typeParams.size()) {
                        continue;
                    }
                    if (chosen != nullptr && chosen != fn) {
                        ambiguous = true;
                        break;
                    }
                    chosen = fn;
                    chosen_subst = subst;
                }
                if (chosen != nullptr && !ambiguous) {
                    instantiate_template(caller, call, chosen, chosen_subst);
                }
            }
        }
    }

    // Whether some `implements ... with Default` (concrete or
    // generic) already provides this candidate's Default: its
    // method body constructs the value, so collection stops
    // here instead of recursing into fields the dispatch never
    // constructs from outside.
    bool has_default_impl(const std::string& candidate) const {
        for (const LirFunction* fn : methods) {
            if (fn->contractName != "Default" || !fn->params.empty() ||
                tail_segment(fn->name) != "default") {
                continue;
            }
            if (fn->typeParams.empty()) {
                if (strip_ref_prefix(fn->returnType) == candidate) {
                    return true;
                }
                continue;
            }
            const std::set<std::string> params(
                fn->typeParams.begin(), fn->typeParams.end());
            Substitution subst;
            if (unify_self_pattern(
                    fn->returnType, candidate, params, subst) &&
                subst.size() == fn->typeParams.size()) {
                return true;
            }
        }
        return false;
    }

    // Every concrete type a Default construction of `type`
    // recurses through from outside: container elements,
    // tuple/shape fields of a derived shape, each once (a
    // recursive type cycles through Vec, so the visited set is
    // what terminates). A hand-written type stops the walk
    // (its method constructs it) and a choice stops it too
    // (`Maybe` is `None`, a hand-written choice dispatches, a
    // derived choice is rejected by design).
    void collect_default_types(
        const std::string& type, std::set<std::string>& visited,
        std::vector<std::string>& out) const {
        const std::string target = strip_ref_prefix(type);
        if (!visited.insert(target).second) {
            return;
        }
        out.push_back(target);
        if (has_default_impl(target)) {
            return;
        }
        const auto resolved = resolve_direct_type(types, target);
        if (!resolved.has_value()) {
            return;
        }
        switch (resolved->kind) {
        case DirectTypeKind::Vec:
        case DirectTypeKind::Array:
            collect_default_types(resolved->element_type, visited, out);
            break;
        // Set/Map/Queue default empty without constructing an
        // element/key/value, so no nested Default copy is
        // needed for them.
        case DirectTypeKind::Tuple:
        case DirectTypeKind::Shape:
            for (const DirectFieldInfo& field : resolved->fields) {
                collect_default_types(field.type, visited, out);
            }
            break;
        default:
            break;
        }
    }

    // A hand-written generic `implements Wrap[T] with Default`
    // reached only through a derived field, a container
    // element, or a `T: Default` bound instantiation has no
    // direct call to instantiate it: the construction dispatch
    // (builder_builtin.cpp) calls the concrete copy, so emit
    // that copy here, deduplicated with any direct call. The
    // pattern is the method's return type (`fn default() ->
    // Wrap[T]` has no receiver). An ambiguous or undetermined
    // match emits nothing and stays rejected by name at
    // admission.
    void instantiate_handwritten_default(
        LirFunction& caller, LirCallInst& call, const std::string& type) {
        std::set<std::string> visited;
        std::vector<std::string> candidates;
        collect_default_types(type, visited, candidates);
        for (const std::string& candidate : candidates) {
            const auto candidate_head = parse_type_head(candidate);
            if (!candidate_head.has_value()) {
                continue;
            }
            const LirFunction* chosen = nullptr;
            Substitution chosen_subst;
            bool ambiguous = false;
            for (const LirFunction* fn : methods) {
                if (fn->typeParams.empty() || fn->contractName != "Default" ||
                    !fn->params.empty() ||
                    tail_segment(fn->name) != "default") {
                    continue;
                }
                const std::set<std::string> params(
                    fn->typeParams.begin(), fn->typeParams.end());
                const auto pattern_head =
                    parse_type_head(strip_ref_prefix(fn->returnType));
                if (!pattern_head.has_value() ||
                    params.contains(pattern_head->base) ||
                    base_tail(pattern_head->base) !=
                        base_tail(candidate_head->base)) {
                    continue;
                }
                Substitution subst;
                if (!unify_self_pattern(
                        fn->returnType, candidate, params, subst) ||
                    subst.size() != fn->typeParams.size()) {
                    continue;
                }
                if (chosen != nullptr && chosen != fn) {
                    ambiguous = true;
                    break;
                }
                chosen = fn;
                chosen_subst = subst;
            }
            if (chosen != nullptr && !ambiguous) {
                instantiate_template(caller, call, chosen, chosen_subst);
            }
        }
    }

    // Rewrite every generic call in one concrete body. `subst`
    // is the enclosing instantiation's substitution (empty for a
    // hand-written function); the body's type spellings were
    // already substituted, so nested calls resolve concretely.
    void rewrite_body(LirFunction& function, const Substitution& subst) {
        (void)subst;
        for (LirBlock& block : function.blocks) {
            for (LirInst& inst : block.insts) {
                // A scheduled drop or discard is where a generic
                // `Drop` impl becomes concrete: seed its copy
                // for every type the drop glue can reach.
                if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                    LirCallInst seed;
                    seed.callee = "drop";
                    instantiate_handwritten_drop(function, seed, drop->type);
                    continue;
                }
                if (const auto* discard =
                        std::get_if<LirDiscardInst>(&inst)) {
                    LirCallInst seed;
                    seed.callee = "drop";
                    instantiate_handwritten_drop(
                        function, seed, discard->value.type);
                    continue;
                }
                auto* call = std::get_if<LirCallInst>(&inst);
                if (call == nullptr) {
                    continue;
                }
                if (call->builtinTag.value_or("") == "Closure.create" ||
                    call->builtinTag.value_or("") ==
                        "Closure.create_move") {
                    // Move captures drop with the closure
                    // environment; their types appear only here.
                    for (const LirValue& arg : call->args) {
                        instantiate_handwritten_drop(
                            function, *call, arg.type);
                    }
                }
                const std::string tag = call->builtinTag.value_or("");
                if (tag == "Generic.call") {
                    instantiate_call(function, *call);
                } else if (tag == "Generic.method") {
                    instantiate_method_call(function, *call);
                } else if (tag == "Default.default") {
                    instantiate_handwritten_default(
                        function, *call, call->type);
                } else if (tag == "Show.show" &&
                           call->builtinReceiver.has_value()) {
                    instantiate_handwritten_show(
                        function, *call, call->builtinReceiver->type);
                } else if (tag == "FString.format") {
                    for (const LirValue& arg : call->args) {
                        instantiate_handwritten_show(function, *call, arg.type);
                    }
                } else if ((tag == "Hash.hash" || tag == "Equal.equal") &&
                           call->builtinReceiver.has_value()) {
                    instantiate_handwritten_hash_equal(
                        function, *call, call->builtinReceiver->type);
                } else if (tag == "Set.literal" || tag == "Map.literal" ||
                           tag == "Set.insert" || tag == "Set.contains" ||
                           tag == "Set.remove" || tag == "Map.insert" ||
                           tag == "Map.get" || tag == "Map.get_mut" ||
                           tag == "Map.contains" ||
                           tag == "Map.remove") {
                    // The key/element type is the contract
                    // dispatch target; a generic hand-written
                    // Hash/Equal for it (or a derived field of
                    // it) needs its concrete copy emitted.
                    const std::string container_type =
                        tag.ends_with(".literal")
                            ? call->type
                            : (call->builtinReceiver.has_value()
                                   ? call->builtinReceiver->type
                                   : std::string{});
                    const auto container = resolve_direct_type(
                        types, strip_ref_prefix(container_type));
                    if (container.has_value() &&
                        (container->kind == DirectTypeKind::Set ||
                         container->kind == DirectTypeKind::Map)) {
                        instantiate_handwritten_hash_equal(
                            function, *call,
                            container->kind == DirectTypeKind::Map
                                ? container->key_type
                                : container->element_type);
                    }
                } else if (tag == "Set.default" || tag == "Map.default" ||
                           tag == "Queue.default" || tag == "Vec.default") {
                    instantiate_handwritten_default(
                        function, *call, call->type);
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
    std::map<std::size_t, std::size_t> appended_closures;
    const auto append_from = [&](
                                 std::map<std::size_t,
                                          std::vector<LirFunction>>& source,
                                 std::map<std::size_t, std::size_t>& done_map) {
        for (std::size_t m = 0; m < out.modules.size(); ++m) {
            LirModule& module = out.modules[m];
            const auto found = source.find(m);
            if (found == source.end()) {
                continue;
            }
            std::size_t& done = done_map[m];
            while (done < found->second.size()) {
                module.decls.push_back(std::move(found->second[done++]));
            }
        }
    };
    const auto append_emitted = [&]() {
        append_from(mono.emitted, appended);
        append_from(mono.emitted_closures, appended_closures);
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
