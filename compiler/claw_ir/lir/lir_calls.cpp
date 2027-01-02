#include "claw_ir/lir/lir_internal.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::frontend {

using namespace lir_detail;

namespace lir_detail {

bool isRuntimeCall(std::string_view callee) {
    return callee == "print" || callee == "println" || callee.starts_with("runtime.");
}

bool isKnownBuiltinMethod(std::string_view name) {
    static const std::unordered_set<std::string> methods = {
        "len",
        // Unicode scalar count on Str/String; `len` above is
        // the UTF-8 byte count (author correction 2027-01-01).
        "chars_count",
        "is_empty",
        "new",
        "get",
        "starts_with",
        "ends_with",
        "contains",
        "span",
        "try_span",
        "capacity",
        // Capacity family (D5): proven-safe like push/pop;
        // reserve aborts on OOM through the runtime fatal, it
        // carries no bounds defect.
        "reserve",
        "try_reserve",
        "shrink_to_fit",
        "clear",
        "truncate",
        "alloc",
        "try_alloc",
        "push",
        "try_push",
        "pop",
        "get_mut",
        "try_get",
        "try_get_mut",
        "reset",
        "take",
        // Explicit integer arithmetic (PRD section 22 point 13):
        // checked_* yields Maybe, wrapping_*/saturating_* cannot
        // overflow-defect, so all classify proven-safe.
        "checked_add",
        "checked_sub",
        "checked_mul",
        "checked_div",
        "checked_rem",
        "checked_neg",
        "wrapping_add",
        "wrapping_sub",
        "wrapping_mul",
        "wrapping_div",
        "wrapping_rem",
        "wrapping_neg",
        "saturating_add",
        "saturating_sub",
        "saturating_mul",
        "saturating_div",
        "saturating_rem",
        "saturating_neg",
        "replace",
        // as_c_str reports interior NUL / unterminated views
        // through its Result; it cannot defect. The confined
        // byte producers only form the {ptr, len} pair.
        "as_c_str",
        "as_bytes",
        "as_mut_bytes",
        // Set/Map/Queue minimal surface + key contracts
        // (2026-12-24): none of these carries a bounds defect;
        // absence is reported through Bool/Maybe results.
        "insert",
        "remove",
        "hash",
        "equal",
        "default",
        "literal",
    };
    return methods.contains(std::string(name));
}

bool isOpaqueExternalType(std::string_view type) {
    return type.starts_with("opaque external result");
}

LirCallKind classifyCallKind(const MirCallInst& call, const std::unordered_set<std::string>& knownFunctions) {
    if (isRuntimeCall(call.callee)) {
        return LirCallKind::Runtime;
    }

    if (call.builtinTag.has_value()) {
        return LirCallKind::Builtin;
    }

    const std::string tail = tailSegment(call.callee);
    if (call.externalInfo.has_value() || isOpaqueExternalType(call.type)) {
        return LirCallKind::External;
    }

    if (knownFunctions.contains(call.callee)) {
        return LirCallKind::Direct;
    }

    if (!call.calleeSymbol.empty()) {
        // Resolved declaration identity: an alias import
        // (`add as left_add`) or a qualified module call is a direct
        // call to that symbol even when the source spelling matches
        // no declared bare name.
        return call.callee.find('.') != std::string::npos
            ? LirCallKind::ModuleDirect
            : LirCallKind::Direct;
    }

    if (call.callee.find('.') != std::string::npos && knownFunctions.contains(tail)) {
        return LirCallKind::ModuleDirect;
    }

    if (call.type == "<unknown>") {
        return LirCallKind::Foreign;
    }

    return LirCallKind::Foreign;
}

LirSafetyTag classifyCallSafety(const MirCallInst& call) {
    if (isRuntimeCall(call.callee)) {
        return LirSafetyTag::ProvenSafe;
    }

    if (call.externalInfo.has_value()) {
        // `foreign c` and untyped dependency calls alike cross an
        // unsafe boundary; no external call is proven safe.
        return LirSafetyTag::UnsafeBoundary;
    }

    if (isOpaqueExternalType(call.type) || call.type == "<unknown>") {
        return LirSafetyTag::UnsafeBoundary;
    }

    const std::string builtinName = call.builtinTag.has_value() ? tailSegment(*call.builtinTag) : tailSegment(call.callee);
    // Safe conversion `<Source>.to[<Target>]` yields Maybe and
    // cannot defect, like checked_*; proven-safe.
    if (builtinName.starts_with("to[") && call.builtinTag.has_value()) {
        return LirSafetyTag::ProvenSafe;
    }
    if (!isKnownBuiltinMethod(builtinName) && !call.builtinTag.has_value()) {
        return LirSafetyTag::None;
    }
    // Bounded span(a, b) and replace(i, v) panic out of range in
    // every mode (PRD section 22), so LIR carries the bounds
    // requirement; whole-collection span() and try_span (None on
    // out of range) need no defect edge. Only a call the frontend
    // tagged as the builtin carries it: a user method that merely
    // shares the name is an ordinary direct call, never a bounds
    // check against a receiver it does not have.
    const bool boundedSpan = builtinName == "span" && call.args.size() == 2;
    return (call.builtinTag.has_value() &&
            (boundedSpan || builtinName == "replace"))
        ? LirSafetyTag::BoundsCheckRequired
        : LirSafetyTag::ProvenSafe;
}

std::string classifyHook(const MirCallInst& call, LirCallKind kind) {
    const std::string tail = tailSegment(call.callee);
    switch (kind) {
    case LirCallKind::Runtime:
        return std::string("runtime.") + tail;
    case LirCallKind::Builtin:
        return std::string("builtin.") + (call.builtinTag.has_value() ? *call.builtinTag : tail);
    case LirCallKind::External: {
        const auto info = lowerExternalInfo(call);
        const std::string abi = sanitizeHookSegment(info && !info->abi.empty() ? info->abi : std::string("unknown"));
        const std::string dependencyRoot = sanitizeHookSegment(
            info && !info->dependencyRoot.empty() ? info->dependencyRoot : tail);
        const std::string linkageName = sanitizeHookSegment(
            info && !info->linkageName.empty() ? info->linkageName : tail);
        return std::string("external.") + abi + "." + dependencyRoot + "." + linkageName;
    }
    case LirCallKind::Foreign:
        return std::string("foreign.") + sanitizeHookSegment(call.callee);
    case LirCallKind::Direct:
    case LirCallKind::ModuleDirect:
        return {};
    }
    return {};
}

std::string callKindName(LirCallKind kind) {
    switch (kind) {
    case LirCallKind::Direct:
        return "direct";
    case LirCallKind::ModuleDirect:
        return "module";
    case LirCallKind::Runtime:
        return "runtime";
    case LirCallKind::Builtin:
        return "builtin";
    case LirCallKind::External:
        return "external";
    case LirCallKind::Foreign:
        return "foreign";
    }
    return "direct";
}

std::string safetySuffix(LirSafetyTag tag) {
    switch (tag) {
    case LirSafetyTag::None:
        return {};
    case LirSafetyTag::ProvenSafe:
        return " [proven-safe]";
    case LirSafetyTag::BoundsCheckRequired:
        return " [bounds-check]";
    case LirSafetyTag::UnsafeBoundary:
        return " [unsafe-boundary]";
    }
    return {};
}

} // namespace lir_detail

} // namespace claw::frontend
