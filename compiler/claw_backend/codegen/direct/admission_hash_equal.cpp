#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

bool is_contract_method_name(const std::string& name, const char* member) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string tail = name.substr(dot + 1);
    return tail == member ||
        tail.rfind(std::string(member) + "$mono$", 0) == 0;
}

// The hand-written contract method for one concrete type, or
// nullptr when absent/ambiguous. Identity is the receiver type
// text (module-qualified), exactly like direct_handwritten_show:
// same-named types in other modules never match, and two
// implementations for one type (which the frontend overlap rule
// forbids) are never guessed between.
const LirFunction* handwritten_contract(
    const DirectProgram& program, std::string_view type_text,
    const char* contract, const char* member, std::size_t params,
    const char* return_type) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const LirFunction* found = nullptr;
    for (const LirFunction* function : program.functions) {
        if (function->contractName != contract ||
            function->params.size() != params ||
            normalize_direct_type(function->returnType) != return_type ||
            !is_contract_method_name(function->name, member)) {
            continue;
        }
        if (strip_direct_ref(normalize_direct_type(
                function->params.front().type)) != target) {
            continue;
        }
        if (contract == std::string("Equal") &&
            strip_direct_ref(normalize_direct_type(
                function->params[1].type)) != target) {
            continue;
        }
        if (found != nullptr && found != function) {
            return nullptr;
        }
        found = function;
    }
    return found;
}

bool is_builtin_hash_equal_type(const std::string& target) {
    // Frozen builtin surface: integers (USize included), Bool,
    // Char, Str, String, and Unit (ratified design decision, 2026-12-24: constant
    // hash, equality always true). Floats are deliberately
    // absent: no hash/equality contract is invented for them.
    return target == "Bool" || target == "Char" || target == "Str" ||
        target == "String" || target == "Unit" ||
        is_direct_integer_type(target);
}

// Innermost type whose Hash/Equal does not lower natively, or
// empty when the whole type does.
std::string contract_blocker(
    const DirectProgram& program, const std::string& normalized,
    const char* contract, std::unordered_set<std::string>& active) {
    const std::string target = strip_direct_ref(normalized);
    if (is_builtin_hash_equal_type(target)) {
        return "";
    }
    // A layout cycle through inline fields cannot reach here
    // (the frontend rejects it), and a cycle through a heap
    // container is blocked at the container itself, so a type
    // already being checked is a blocker, never a coinductive
    // success: hashing it would recurse through storage this
    // contract does not define.
    if (active.contains(target)) {
        return target;
    }
    const auto resolved = resolve_direct_type(program, target);
    if (!resolved.has_value()) {
        return target;
    }
    // A hand-written implementation is the type's own contract:
    // dispatch to it and never recurse into fields it may hash
    // or compare differently (or not at all).
    const bool manual =
        (resolved->kind == DirectTypeKind::Shape ||
         resolved->kind == DirectTypeKind::Choice) &&
        (contract == std::string("Hash")
             ? direct_handwritten_hash(program, target) != nullptr
             : direct_handwritten_equal(program, target) != nullptr);
    if (manual) {
        return "";
    }
    if (resolved->kind != DirectTypeKind::Shape) {
        return target;
    }
    const LirShape* shape =
        find_direct_shape(program, type_base_name(target));
    if (shape == nullptr || shape->isViewShape ||
        std::find(shape->derivedContracts.begin(),
                  shape->derivedContracts.end(),
                  contract) == shape->derivedContracts.end()) {
        return target;
    }
    active.insert(target);
    for (const DirectFieldInfo& field : resolved->fields) {
        const std::string blocker =
            contract_blocker(program, field.type, contract, active);
        if (!blocker.empty()) {
            active.erase(target);
            return blocker;
        }
    }
    active.erase(target);
    return "";
}

} // namespace

const LirFunction* direct_handwritten_hash(
    const DirectProgram& program, std::string_view type_text) {
    // `fn hash(self: ref) -> UInt64`: one receiver parameter.
    return handwritten_contract(
        program, type_text, "Hash", "hash", 1, "UInt64");
}

const LirFunction* direct_handwritten_equal(
    const DirectProgram& program, std::string_view type_text) {
    // `fn equal(self: ref, other: ref Self) -> Bool`: receiver
    // plus the compared value, both borrowed.
    return handwritten_contract(
        program, type_text, "Equal", "equal", 2, "Bool");
}

std::string direct_hash_blocker(
    const DirectProgram& program, std::string_view type_text) {
    std::unordered_set<std::string> active;
    return contract_blocker(
        program, normalize_direct_type(type_text), "Hash", active);
}

std::string direct_equal_blocker(
    const DirectProgram& program, std::string_view type_text) {
    std::unordered_set<std::string> active;
    return contract_blocker(
        program, normalize_direct_type(type_text), "Equal", active);
}

bool direct_hash_supported(
    const DirectProgram& program, std::string_view type_text) {
    return direct_hash_blocker(program, type_text).empty();
}

bool direct_equal_supported(
    const DirectProgram& program, std::string_view type_text) {
    return direct_equal_blocker(program, type_text).empty();
}

} // namespace claw::codegen::direct
