#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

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
        const bool builtin_choice = base == "Maybe" || base == "Result";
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


} // namespace claw::codegen::direct
