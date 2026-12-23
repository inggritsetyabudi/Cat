#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

// `Secret.show`, or the monomorphized copy of a generic
// implementation (`Wrap.show$mono$Int32`).
bool is_show_method_name(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string member = name.substr(dot + 1);
    return member == "show" || member.starts_with("show$mono$");
}

// Innermost type whose Show does not lower natively, or empty
// when the whole type does (direct_show_supported).
std::string show_blocker(
    const DirectProgram& program, const std::string& normalized,
    std::unordered_set<std::string>& active) {
    const std::string target = strip_direct_ref(normalized);
    if (target == "Bool" || target == "Char" || target == "Float32" ||
        target == "Float64" || target == "Str" || target == "String" ||
        target == "Unit" || is_direct_integer_type(target)) {
        return "";
    }
    // Hand-written Show is a leaf: rendering dispatches to the
    // method, whose own body was admission-checked as an
    // ordinary function (it may render derived types, and a
    // derived type may dispatch back here, through the outlined
    // Show glue and the method call -- never inline expansion).
    if (direct_manual_show_function(program, target) != nullptr) {
        return "";
    }
    // A layout cycle through inline fields cannot reach here
    // (the frontend rejects it), but never recurse forever on
    // malformed LIR: a type already being checked holds.
    if (active.contains(target)) {
        return "";
    }
    const auto resolved = resolve_direct_type(program, target);
    if (!resolved.has_value()) {
        return target;
    }
    switch (resolved->kind) {
    case DirectTypeKind::Vec:
    case DirectTypeKind::Array:
    case DirectTypeKind::Span:
    case DirectTypeKind::Range: {
        // Container Show in construction form (PRD section 22
        // point 3): `vec[1, 2]`, `[1, 2]` for Array and for
        // Span (a Span has no literal of its own; it renders
        // the elements it views), `1..4` / `1..=4` for Range.
        // The element recurses through its own Show; a cycle
        // through a heap container (`Node { kids: Vec[Node] }`)
        // holds at the active set above, exactly as the
        // outlined rendering recurses through a call.
        active.insert(target);
        const std::string blocker =
            show_blocker(program, resolved->element_type, active);
        active.erase(target);
        return blocker;
    }
    case DirectTypeKind::Tuple: {
        active.insert(target);
        for (const DirectFieldInfo& field : resolved->fields) {
            const std::string blocker =
                show_blocker(program, field.type, active);
            if (!blocker.empty()) {
                active.erase(target);
                return blocker;
            }
        }
        active.erase(target);
        return "";
    }
    case DirectTypeKind::Shape: {
        const LirShape* shape = find_direct_shape(program, type_base_name(target));
        if (shape == nullptr || shape->isViewShape ||
            std::find(shape->derivedContracts.begin(),
                      shape->derivedContracts.end(),
                      "Show") == shape->derivedContracts.end()) {
            return target;
        }
        active.insert(target);
        for (const DirectFieldInfo& field : resolved->fields) {
            const std::string blocker =
                show_blocker(program, field.type, active);
            if (!blocker.empty()) {
                active.erase(target);
                return blocker;
            }
        }
        active.erase(target);
        return "";
    }
    case DirectTypeKind::Choice: {
        const std::string base = type_base_name(target);
        // `ArenaError` is the builtin payload-less failure choice
        // of `try_get`/`try_get_mut` (PRD section 21): its Show is
        // the variant's construction form (`StaleId`, `ForeignId`,
        // `OutOfBounds`), exactly like a derived choice renders
        // its declared variant name. The exact unqualified name
        // plus the three payload-less cases pin the builtin; a
        // same-named choice from another module keeps the
        // ordinary derived-Show rule below.
        const bool arena_error = target == "ArenaError" &&
            resolved->cases.size() == 3 &&
            resolved->cases[0].name == "StaleId" &&
            resolved->cases[1].name == "ForeignId" &&
            resolved->cases[2].name == "OutOfBounds" &&
            resolved->cases[0].payload_types.empty() &&
            resolved->cases[1].payload_types.empty() &&
            resolved->cases[2].payload_types.empty();
        const bool builtin_choice =
            base == "Maybe" || base == "Result" || arena_error;
        const LirChoice* choice = builtin_choice
            ? nullptr
            : find_direct_choice(program, base);
        if (!builtin_choice &&
            (choice == nullptr ||
             std::find(choice->derivedContracts.begin(),
                       choice->derivedContracts.end(),
                       "Show") == choice->derivedContracts.end())) {
            return target;
        }
        active.insert(target);
        for (const DirectCaseInfo& item : resolved->cases) {
            for (const std::string& payload : item.payload_types) {
                const std::string blocker =
                    show_blocker(program, payload, active);
                if (!blocker.empty()) {
                    active.erase(target);
                    return blocker;
                }
            }
        }
        active.erase(target);
        return "";
    }
    default:
        return target;
    }
}

} // namespace

std::string direct_show_blocker(
    const DirectProgram& program, std::string_view type_text) {
    std::unordered_set<std::string> active;
    return show_blocker(
        program, normalize_direct_type(type_text), active);
}

bool direct_show_supported(
    const DirectProgram& program, std::string_view type_text) {
    return direct_show_blocker(program, type_text).empty();
}

const LirFunction* direct_manual_show_function(
    const DirectProgram& program, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const LirFunction* match = nullptr;
    for (const LirFunction* function : program.functions) {
        if (function->contractName != "Show" ||
            !function->typeParams.empty() ||
            function->params.size() != 1 ||
            !is_show_method_name(function->name) ||
            normalize_direct_type(function->returnType) != "String") {
            continue;
        }
        const std::string self_type =
            normalize_direct_type(function->params.front().type);
        if (!is_direct_ref_type(self_type) ||
            strip_direct_ref(self_type) != target) {
            continue;
        }
        if (match != nullptr) {
            // Two implementations for one type are an overlap
            // the frontend rejects; never pick one silently.
            return nullptr;
        }
        match = function;
    }
    return match;
}


} // namespace claw::codegen::direct
