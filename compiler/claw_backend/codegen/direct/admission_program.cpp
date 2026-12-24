#include "claw_backend/codegen/direct/admission_internal.h"

#include <optional>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

void validate_static(const DirectProgram& program, const LirStatic& static_decl) {
    const std::string normalized = normalize_direct_type(static_decl.type);
    static const std::unordered_set<std::string> admitted_static_types = {
        "Bool", "Char", "Str", "Unit",
        "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
        "Float32", "Float64"};
    const bool is_pool_static = starts_with(normalized, "Pool[");
    if (!admitted_static_types.contains(normalized) && !is_pool_static) {
        reject_admission("static '" + static_decl.name + "' type '" + static_decl.type +
            "' is not supported by the native backend yet.");
    }
    if (is_pool_static) {
        const auto resolved = resolve_direct_type(program, normalized);
        if (!resolved.has_value() || resolved->kind != DirectTypeKind::Pool) {
            reject_admission("static '" + static_decl.name + "' type '" +
                static_decl.type +
                "' is not an admitted Pool[T, N] type.");
        }
    }
    if (is_pool_static && static_decl.value != "Pool.new") {
        reject_admission("static '" + static_decl.name + "' value '" +
            static_decl.value +
            "' is not the empty Pool constructor constant.");
    }
    if (static_decl.link.linkage != LinkageKind::Internal &&
        static_decl.link.linkage != LinkageKind::Shared) {
        reject_admission("static '" + static_decl.name +
            "' linkage is not supported by the native backend yet (only internal/shared).");
    }
    if (static_decl.link.symbol.empty() || static_decl.link.symbol == "main" ||
        starts_with(static_decl.link.symbol, "claw.runtime.") ||
        starts_with(static_decl.link.symbol, "llvm.")) {
        reject_admission("static '" + static_decl.name + "' symbol '" + static_decl.link.symbol +
            "' collides with the direct native entry/runtime symbols.");
    }
    if (is_direct_integer_type(normalized) || normalized == "Char") {
        const auto integer = parse_integer_literal_value(static_decl.value);
        if (!integer.has_value() || !integer_literal_fits_type(*integer, normalized)) {
            reject_admission("static '" + static_decl.name + "' value '" + static_decl.value +
                "' is not a valid " + normalized + " constant.");
        }
    } else if (normalized == "Bool") {
        if (static_decl.value != "true" && static_decl.value != "false") {
            reject_admission("static '" + static_decl.name + "' value '" + static_decl.value +
                "' is not a Bool constant.");
        }
    } else if (normalized == "Float32" || normalized == "Float64") {
        if (!float_literal_bits(static_decl.value, normalized).has_value()) {
            reject_admission("static '" + static_decl.name + "' value '" + static_decl.value +
                "' is not a valid " + normalized + " constant.");
        }
    } else if (normalized == "Str") {
        if (!decode_string_literal_text(static_decl.value).has_value()) {
            reject_admission("static '" + static_decl.name + "' value '" + static_decl.value +
                "' is not a quoted Str literal constant.");
        }
    }
    // No fallback constant is invented here.
}

} // namespace admission_detail

namespace {

// Semantic analysis injects the builtin Result/Maybe choice templates into
// every module (module) that does not declare them, so a workspace program
// carries one identical copy per module, differing only in its module-local
// linkage symbol. Those copies are one type: admission keeps the first and
// drops later identical copies. A user choice that merely reuses the name
// with a different shape is not the synthetic template and stays an
// ambiguous duplicate, as does any other duplicated choice.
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

} // namespace

const LirFunction* resolve_direct_callee(
    const DirectProgram& program, std::string_view callee,
    std::string_view callee_symbol) {
    if (!callee_symbol.empty()) {
        const auto found = program.functions_by_symbol.find(std::string(callee_symbol));
        return found != program.functions_by_symbol.end() ? found->second : nullptr;
    }
    if (const auto found = program.functions_by_name.find(std::string(callee));
        found != program.functions_by_name.end()) {
        return found->second;
    }
    const std::string tail = tail_segment(callee);
    if (const auto found = program.functions_by_name.find(tail);
        found != program.functions_by_name.end()) {
        return found->second;
    }
    return nullptr;
}


const LirShape* find_direct_shape(const DirectProgram& program, std::string_view base) {
    if (const auto found = program.shapes_by_symbol.find(std::string(base));
        found != program.shapes_by_symbol.end()) {
        return found->second;
    }
    const auto found = program.shapes_by_name.find(std::string(base));
    return found != program.shapes_by_name.end() ? found->second : nullptr;
}

const LirChoice* find_direct_choice(const DirectProgram& program, std::string_view base) {
    if (const auto found = program.choices_by_symbol.find(std::string(base));
        found != program.choices_by_symbol.end()) {
        return found->second;
    }
    const auto found = program.choices_by_name.find(std::string(base));
    return found != program.choices_by_name.end() ? found->second : nullptr;
}

const LirStatic* find_direct_static(
    const DirectProgram& program, std::string_view module_name, std::string_view name) {
    if (!module_name.empty()) {
        const std::string symbol = std::string(module_name) + "::" + std::string(name);
        if (const auto found = program.statics_by_symbol.find(symbol);
            found != program.statics_by_symbol.end()) {
            return found->second;
        }
    }
    const auto found = program.statics_by_name.find(std::string(name));
    return found != program.statics_by_name.end() ? found->second : nullptr;
}

DirectProgram admit_direct_program(
    const LirProgram& program, bool require_entry,
    std::unordered_map<std::string, std::string> module_paths) {
    DirectProgram admitted;
    admitted.module_paths = std::move(module_paths);
    std::unordered_set<std::string> global_symbols;
    std::unordered_set<std::string> named_struct_symbols;
    for (const LirModule& module : program.modules) {
        for (const LirDecl& decl : module.decls) {
            if (const auto* function = std::get_if<LirFunction>(&decl)) {
                if (!global_symbols.insert(function->linkage.symbol).second) {
                    reject_admission("duplicate global symbol '" + function->linkage.symbol +
                        "'. Hint: two modules with the same module name cannot both define '" +
                        function->name + "'; rename one module or one function.");
                }
                admitted.functions_by_symbol.emplace(function->linkage.symbol, function);
                // Same bare name in another module is a distinct
                // identity, not an error; it only makes identity-less
                // bare resolution ambiguous (nullptr sentinel).
                if (const auto existing = admitted.functions_by_name.find(function->name);
                    existing != admitted.functions_by_name.end()) {
                    existing->second = nullptr;
                } else {
                    admitted.functions_by_name.emplace(function->name, function);
                }
                admitted.functions.push_back(function);
            } else if (const auto* static_decl = std::get_if<LirStatic>(&decl)) {
                if (!global_symbols.insert(static_decl->link.symbol).second) {
                    reject_admission("duplicate global symbol '" + static_decl->link.symbol +
                        "'. Hint: two modules with the same module name cannot both define '" +
                        static_decl->name + "'; rename one module or one static.");
                }
                admitted.statics_by_symbol.emplace(static_decl->link.symbol, static_decl);
                if (const auto existing = admitted.statics_by_name.find(static_decl->name);
                    existing != admitted.statics_by_name.end()) {
                    existing->second = nullptr;
                } else {
                    admitted.statics_by_name.emplace(static_decl->name, static_decl);
                }
                admitted.statics.push_back(static_decl);
            } else if (const auto* shape = std::get_if<LirShape>(&decl)) {
                // Declarations are collected for type resolution, including
                // the template decls every real program carries; an
                // unreferenced declaration is never emitted or validated.
                if (!shape->linkage.symbol.empty() &&
                    !named_struct_symbols.insert(shape->linkage.symbol).second) {
                    reject_admission("duplicate named struct symbol '" +
                        shape->linkage.symbol + "'. Hint: two modules with the same module "
                        "name cannot both define '" + shape->name +
                        "'; rename one module or one shape.");
                }
                if (!shape->linkage.symbol.empty()) {
                    admitted.shapes_by_symbol.emplace(shape->linkage.symbol, shape);
                }
                if (const auto existing = admitted.shapes_by_name.find(shape->name);
                    existing != admitted.shapes_by_name.end()) {
                    existing->second = nullptr;
                } else {
                    admitted.shapes_by_name.emplace(shape->name, shape);
                }
            } else if (const auto* choice = std::get_if<LirChoice>(&decl)) {
                const auto existing = admitted.choices_by_name.find(choice->name);
                const bool identical_synthetic_copy =
                    existing != admitted.choices_by_name.end() &&
                    existing->second != nullptr &&
                    is_synthetic_builtin_choice(*existing->second) &&
                    is_synthetic_builtin_choice(*choice);
                if (!identical_synthetic_copy && !choice->linkage.symbol.empty() &&
                    !named_struct_symbols.insert(choice->linkage.symbol).second) {
                    reject_admission("duplicate named struct symbol '" +
                        choice->linkage.symbol + "'. Hint: two modules with the same module "
                        "name cannot both define '" + choice->name +
                        "'; rename one module or one choice.");
                }
                if (!choice->linkage.symbol.empty()) {
                    // Register every copy by symbol, including synthetic
                    // Result/Maybe copies, so a qualified spelling of
                    // any module's copy resolves to that copy.
                    admitted.choices_by_symbol.emplace(choice->linkage.symbol, choice);
                }
                if (identical_synthetic_copy) {
                    // Identical per-module copy of the builtin Result/Maybe
                    // template; the first copy already resolves the bare name.
                    continue;
                }
                if (existing != admitted.choices_by_name.end()) {
                    existing->second = nullptr;
                } else {
                    admitted.choices_by_name.emplace(choice->name, choice);
                }
            }
        }
    }
    for (const LirStatic* static_decl : admitted.statics) {
        validate_static(admitted, *static_decl);
    }
    for (const LirFunction* function : admitted.functions) {
        validate_function(admitted, *function);
        if (function->linkage.symbol == program.entrySymbol) {
            if (admitted.entry_function != nullptr) {
                reject_admission("entry symbol '" + program.entrySymbol + "' is ambiguous.");
            }
            admitted.entry_function = function;
        }
    }
    if (admitted.entry_function == nullptr) {
        if (!require_entry) {
            return admitted;
        }
        reject_admission("entry symbol '" + program.entrySymbol +
            "' does not resolve to a supported function.");
    }
    if (!admitted.entry_function->params.empty()) {
        reject_admission("entry function '" + admitted.entry_function->name +
            "' takes parameters; the native entry point must take none.");
    }
    if (admitted.entry_function->returnPassKind == AbiPassKind::Indirect ||
        admitted.entry_function->returnPassKind == AbiPassKind::Borrow) {
        // The main wrapper calls the entry with scalar arity; an
        // indirect/borrow return would produce invalid IR.
        reject_admission("entry function '" + admitted.entry_function->name +
            "' returns a view, which the native entry point cannot do ("
            "return an owned Unit or Int32 instead).");
    }
    const std::string entry_return = normalize_direct_type(admitted.entry_function->returnType);
    if (entry_return != "Unit" && entry_return != "Int32") {
        reject_admission("entry function '" + admitted.entry_function->name + "' returns '" +
            admitted.entry_function->returnType +
            "'; the native entry point must return Unit or Int32.");
    }
    return admitted;
}

} // namespace claw::codegen::direct
