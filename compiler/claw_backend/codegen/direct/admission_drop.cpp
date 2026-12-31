#include "claw_backend/codegen/direct/admission_internal.h"

#include <string>
#include <string_view>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

bool is_drop_method_name(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string member = name.substr(dot + 1);
    return member == "drop" || member.rfind("drop$mono$", 0) == 0;
}

} // namespace

const LirFunction* direct_drop_method(
    const DirectProgram& program, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const LirFunction* found = nullptr;
    for (const LirFunction* function : program.functions) {
        // The builtin identity decides: a user contract that
        // happens to be spelled `Drop` in another module is an
        // ordinary contract and is never called automatically.
        const bool builtin_drop =
            function->contractIdentity == "builtin::Drop" ||
            (function->contractIdentity.empty() &&
             function->contractName == "Drop");
        if (!builtin_drop || function->params.size() != 1 ||
            normalize_direct_type(function->returnType) != "Unit" ||
            !is_drop_method_name(function->name)) {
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

} // namespace claw::codegen::direct
