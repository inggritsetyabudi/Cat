#include "backend/codegen/direct/admission_internal.h"

#include <optional>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

void validate_static(const LirStatic& static_decl) {
    const std::string normalized = normalize_direct_type(static_decl.type);
    static const std::unordered_set<std::string> admitted_static_types = {
        "Bool", "Char", "Str",
        "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
        "Float32", "Float64"};
    if (!admitted_static_types.contains(normalized)) {
        reject_admission("static '" + static_decl.name + "' type '" + static_decl.type +
            "' is not supported by the native backend yet.");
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

DirectProgram admit_direct_program(const LirProgram& program) {
    DirectProgram admitted;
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
                if (admitted.statics_by_name.contains(function->name)) {
                    reject_admission("function name '" + function->name +
                        "' duplicates a static name.");
                }
                admitted.functions.push_back(function);
            } else if (const auto* static_decl = std::get_if<LirStatic>(&decl)) {
                if (!admitted.statics_by_name.emplace(static_decl->name, static_decl).second) {
                    reject_admission("duplicate static name '" + static_decl->name + "'.");
                }
                if (admitted.functions_by_name.contains(static_decl->name)) {
                    reject_admission("static name '" + static_decl->name +
                        "' duplicates a function name.");
                }
                if (!global_symbols.insert(static_decl->link.symbol).second) {
                    reject_admission("duplicate global symbol '" + static_decl->link.symbol + "'.");
                }
                admitted.statics.push_back(static_decl);
            } else if (const auto* shape = std::get_if<LirShape>(&decl)) {
                // Declarations are collected for type resolution, including
                // the template decls every real program carries; an
                // unreferenced declaration is never emitted or validated.
                if (admitted.choices_by_name.contains(shape->name) ||
                    !admitted.shapes_by_name.emplace(shape->name, shape).second) {
                    reject_admission("duplicate or ambiguous shape declaration '" +
                        shape->name + "'.");
                }
                if (!shape->linkage.symbol.empty() &&
                    !named_struct_symbols.insert(shape->linkage.symbol).second) {
                    reject_admission("duplicate named struct symbol '" +
                        shape->linkage.symbol + "'.");
                }
            } else if (const auto* choice = std::get_if<LirChoice>(&decl)) {
                if (const auto existing = admitted.choices_by_name.find(choice->name);
                    existing != admitted.choices_by_name.end() &&
                    is_synthetic_builtin_choice(*existing->second) &&
                    is_synthetic_builtin_choice(*choice)) {
                    // Identical per-module copy of the builtin Result/Maybe
                    // template; the first copy already resolves the type.
                    continue;
                }
                if (admitted.shapes_by_name.contains(choice->name) ||
                    !admitted.choices_by_name.emplace(choice->name, choice).second) {
                    reject_admission("duplicate or ambiguous choice declaration '" +
                        choice->name + "'.");
                }
                if (!choice->linkage.symbol.empty() &&
                    !named_struct_symbols.insert(choice->linkage.symbol).second) {
                    reject_admission("duplicate named struct symbol '" +
                        choice->linkage.symbol + "'.");
                }
            }
        }
    }
    for (const LirStatic* static_decl : admitted.statics) {
        validate_static(*static_decl);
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
