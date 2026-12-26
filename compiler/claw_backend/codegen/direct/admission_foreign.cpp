#include "claw_backend/codegen/direct/admission_internal.h"

#include <cctype>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {
namespace {

// The one external boundary proven today (PRD section 22.6): a
// `foreign c` signature declared in code and called inside
// `raw { }`, whose parameters and return are FFI-stable scalars,
// plus a borrowed `raw CStr` parameter (ratified design decision, 2026-12-26) whose
// only producer is `text.as_c_str()`. Untyped dependency calls
// (opaque results; no signature exists for them anywhere) and
// aggregates have no proven C ABI here and stay rejected by
// name; a `raw CStr` return likewise.
bool is_safe_external_scalar(std::string_view normalized_type) {
    // Only widths whose C ABI needs no extension attributes and whose
    // Cat representation matches C exactly. Bool (i1 vs _Bool i8),
    // Char (i32 vs char i8), small ints (signext/zeroext unproven)
    // and Int128 (byval/memory class) stay outside until proven with
    // fixtures; the proven contract is abi="c" Int32/Int64 libc.
    static const std::unordered_set<std::string> scalars = {
        "Int32", "Int64", "UInt32", "UInt64", "USize",
        "Float32", "Float64",
    };
    return scalars.contains(std::string(normalized_type));
}

bool is_linkage_name(std::string_view name) {
    if (name.empty() ||
        (std::isalpha(static_cast<unsigned char>(name.front())) == 0 &&
         name.front() != '_')) {
        return false;
    }
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_') {
            return false;
        }
    }
    return true;
}

} // namespace

void validate_external_call(FunctionContext& context, const LirCallInst& call) {
    const auto& info = *call.externalInfo;
    if (call.kind != LirCallKind::External) {
        reject_admission(context.where() + ": call '" + call.callee +
            "' carries external metadata but is not an external call.");
    }
    if (info.opaqueResult) {
        // An untyped dependency call: no signature exists for it
        // anywhere (claw.toml declares none; `foreign c` in code is
        // the only typed form), so no boundary is proven.
        reject_admission(context.where() + ": raw-only or opaque external call '" +
            call.callee + "' is not supported by the native backend yet "
            "(no backend supports it yet). Hint: declare the signature "
            "in code, in a `foreign c { ... }` block, and call it inside "
            "`raw { ... }` behind a safe wrapper.");
    }
    // `foreign c` (PRD section 22.6): sema confines the call to
    // `raw { }` behind a safe wrapper; admission re-checks the
    // fence. The symbol resolves against the default libc plus
    // any `[link] libraries` from claw.toml on the LLD link
    // line; signatures themselves live only in code.
    const bool in_raw_region =
        context.block_index < context.function.blocks.size() &&
        context.function.blocks[context.block_index].rawRegion.has_value();
    if (!in_raw_region) {
        reject_admission(context.where() + ": `foreign c` call '" +
            call.callee + "' is outside a `raw { }` block, so the "
            "native backend cannot compile it. Hint: call it inside "
            "`raw { ... }` behind a safe wrapper function.");
    }
    if (info.abi != "c" || !is_linkage_name(info.linkageName) ||
        info.linkageName == "main" ||
        starts_with(info.linkageName, "claw") ||
        starts_with(info.linkageName, "llvm")) {
        reject_admission(context.where() + ": external call '" + call.callee +
            "' linkage '" + info.linkageName + "' (abi '" + info.abi +
            "') is not supported by the native backend yet.");
    }
    for (const LirFunction* function : context.program.functions) {
        if (function->linkage.symbol == info.linkageName) {
            reject_admission(context.where() + ": external symbol '" +
                info.linkageName + "' collides with a Cat function symbol.");
        }
    }
    for (const LirStatic* static_decl : context.program.statics) {
        if (static_decl->link.symbol == info.linkageName) {
            reject_admission(context.where() + ": external symbol '" +
                info.linkageName + "' collides with a Cat static symbol.");
        }
    }

    const std::string return_type = normalize_direct_type(call.type);
    if (return_type == "CStr") {
        reject_admission(context.where() + ": `foreign c` call '" + call.callee +
            "' return type 'raw CStr' is rejected by name (only "
            "scalar parameters, a borrowed `raw CStr` parameter "
            "from `as_c_str()`, and a scalar or Unit return cross "
            "the proven boundary; a returned C string has no "
            "decided ownership, nullability or freeing rule, so "
            "it cannot be stored or read safely). Hint: return a "
            "scalar (for example a length or status) from the C "
            "function.");
    }
    if (return_type != "Unit" && !is_safe_external_scalar(return_type)) {
        reject_admission(context.where() + ": external call '" + call.callee +
            "' return type '" + call.type +
            "' is not a supported safe external scalar type.");
    }
    if (return_type == "Unit" && call.result.has_value()) {
        reject_admission(context.where() + ": external call '" + call.callee +
            "' binds a result from a Unit return.");
    }

    std::string signature = return_type + "(";
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        const std::string arg_type = normalize_direct_type(call.args[i].type);
        if (arg_type == "CStr") {
            // The borrowed C string parameter: sema proves the
            // value is the Ok payload of `as_c_str()` confined
            // to this argument; admission re-checks the type
            // and the raw region (above) as the second fence.
            validate_value(context, call.args[i], arg_type,
                           "external call argument");
            if (i > 0) {
                signature += ", ";
            }
            signature += arg_type;
            continue;
        }
        if (!is_safe_external_scalar(arg_type)) {
            reject_admission(context.where() + ": external call '" + call.callee +
                "' argument type '" + call.args[i].type +
                "' is not a supported safe external scalar type.");
        }
        validate_value(context, call.args[i], arg_type, "external call argument");
        if (i > 0) {
            signature += ", ";
        }
        signature += arg_type;
    }
    signature += ")";

    const auto [it, inserted] =
        context.program.external_signatures.emplace(info.linkageName, signature);
    if (!inserted && it->second != signature) {
        reject_admission(context.where() + ": external symbol '" +
            info.linkageName + "' is declared with conflicting signatures '" +
            it->second + "' and '" + signature + "'.");
    }
}

} // namespace admission_detail

} // namespace claw::codegen::direct
