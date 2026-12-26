#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

bool is_show_method_name(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string member = name.substr(dot + 1);
    return member == "show" || member.rfind("show$mono$", 0) == 0;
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
    // A recursive type cycles through a heap indirection
    // (Node { kids: Vec[Node] }): the outlined Show glue is a
    // real function call, so a type already being checked holds
    // and recursion depth follows the data, not the type. A
    // layout cycle through inline fields cannot reach here (the
    // frontend rejects it), and this also never recurses
    // forever on malformed LIR.
    if (active.contains(target)) {
        return "";
    }
    const auto resolved = resolve_direct_type(program, target);
    if (!resolved.has_value()) {
        return target;
    }
    // A hand-written `implements ... with Show` method is the
    // type's own Show: dispatch to it exactly as a direct
    // `value.show()` call does. This wins over every builtin or
    // derived rendering of the same type (the frontend overlap
    // rule keeps the two from coexisting), and a generic impl
    // reaches here as its concrete monomorphized copy.
    if ((resolved->kind == DirectTypeKind::Shape ||
         resolved->kind == DirectTypeKind::Choice) &&
        direct_handwritten_show(program, target) != nullptr) {
        return "";
    }
    switch (resolved->kind) {
    case DirectTypeKind::Anchor: {
        // Construction form (ratified design decision, 2026-12-23): `Anchor.new(
        // payload)` -- the payload recurses through its own
        // Show. `Id`/`Arena`/`Pool` stay blockers: `Id` is
        // opaque with no printing (PRD section 21 point 2) and
        // Arena/Pool have no construction expression naming
        // their elements, so no text form is invented for them.
        active.insert(target);
        const std::string blocker =
            show_blocker(program, resolved->element_type, active);
        active.erase(target);
        return blocker;
    }
    case DirectTypeKind::Vec:
    case DirectTypeKind::Array:
    case DirectTypeKind::Span:
    case DirectTypeKind::Range: {
        // Construction form (ratified design decision, 2026-12-23): a collection
        // prints as its literal `[element, ...]`, a range as
        // `start..end` / `start..=end`, elements recursing
        // through their own Show with no extra quoting.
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
        // ArenaError is a builtin payload-less choice like
        // Maybe/Result: it prints its variant name
        // (`StaleId` / `ForeignId` / `OutOfBounds`), the
        // construction form of a payload-less variant.
        const bool builtin_choice =
            base == "Maybe" || base == "Result" || base == "ArenaError" ||
            base == "CStrError";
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

const LirFunction* direct_handwritten_show(
    const DirectProgram& program, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const LirFunction* found = nullptr;
    for (const LirFunction* function : program.functions) {
        if (function->contractName != "Show" ||
            function->params.size() != 1 ||
            normalize_direct_type(function->returnType) != "String" ||
            !is_show_method_name(function->name)) {
            continue;
        }
        if (strip_direct_ref(normalize_direct_type(
                function->params.front().type)) != target) {
            continue;
        }
        if (found != nullptr && found != function) {
            // Two implementations for one type cannot coexist
            // (frontend overlap rule); never guess between them.
            return nullptr;
        }
        found = function;
    }
    return found;
}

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

} // namespace claw::codegen::direct
