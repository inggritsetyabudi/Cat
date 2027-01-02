#include "claw_backend/codegen/direct/admission_internal.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace {

// `Id`/`Arena`/`Pool` have no `Show`/`Default` by design
// (ratified design decision, 2026-12-23), not as a staged lowering gap: `Id` is
// an opaque handle, and Arena/Pool have no construction
// expression naming their elements, so no text form or
// default container is invented for them. The diagnostic
// tutors taking the element through `get`/`try_get` and
// showing that element (or a field of it), or constructing
// the container explicitly. Empty for every other blocker,
// which keeps the generic staged message.
std::string no_show_default_design_hint(
    const std::string& blocker, const std::string& contract) {
    const std::string base =
        type_base_name(strip_direct_ref(normalize_direct_type(blocker)));
    if (base != "Id" && base != "Arena" && base != "Pool") {
        return "";
    }
    if (contract == "Show" && base == "Id") {
        return "'" + blocker +
               "' is an opaque handle and does not implement "
               "`Show` by design; do not show the handle itself "
               "-- take the element through `get(id)` on its "
               "`Arena`/`Pool` (or `try_get(id)`) and show that "
               "element, or a field of it, instead.";
    }
    if (contract == "Show") {
        return "'" + blocker +
               "' does not implement `Show` by design; a "
               "container has no construction expression naming "
               "its elements, so no text form is invented for "
               "it -- take an element through `get(id)` (or "
               "`try_get(id)`) and show that element, or a "
               "field of it, instead.";
    }
    if (base == "Id") {
        return "'" + blocker +
               "' is an opaque handle and does not implement "
               "`Default` by design; a handle only comes from "
               "`alloc`/`try_alloc` on its `Arena`/`Pool`, so "
               "construct the container explicitly "
               "(`Arena[T].new()` / `Pool[T, N].new()`) and "
               "allocate, or wrap the value in your own shape "
               "and implement `Default` for the wrapper.";
    }
    return "'" + blocker +
           "' does not implement `Default` by design; no "
           "default container is chosen for you -- construct "
           "it explicitly (`Arena[T].new()` / "
           "`Pool[T, N].new()`), or wrap the value in your "
           "own shape and implement `Default` for the wrapper.";
}

// A receiver identity the user wrote (`pool`, `holder`) may be
// named in a diagnostic; a compiler temporary (`%t2`, a field or
// index projection result) must never leak into one. Returns
// " 'name'" for a user name and "" for a temporary, so callers
// write "receiver" + receiver_display(text) + " does not ...".
std::string receiver_display(const std::string& text) {
    if (text.empty() || text.front() == '%') {
        return "";
    }
    return " '" + text + "'";
}

bool default_supported(
    const DirectProgram& program, const std::string& normalized,
    std::unordered_set<std::string>& active) {
    const std::string target = strip_direct_ref(normalized);
    if (target == "Bool" || target == "Char" || target == "Float32" ||
        target == "Float64" || target == "Str" || target == "String" ||
        target == "Unit" || is_direct_integer_type(target)) {
        return true;
    }
    const auto resolved = resolve_direct_type(program, target);
    if (!resolved.has_value()) {
        return false;
    }
    // A hand-written `implements ... with Default` method is
    // the type's own Default: dispatch to it exactly as a
    // direct `Type.default()` call does. This wins over every
    // builtin or derived construction of the same type (the
    // frontend overlap rule keeps the two from coexisting),
    // and a generic impl reaches here as its concrete
    // monomorphized copy. The method body is admitted as an
    // ordinary function, so its own construction needs no
    // recursion here.
    if ((resolved->kind == DirectTypeKind::Shape ||
         resolved->kind == DirectTypeKind::Choice) &&
        direct_handwritten_default(program, target) != nullptr) {
        return true;
    }
    switch (resolved->kind) {
    case DirectTypeKind::Vec:
    case DirectTypeKind::Set:
    case DirectTypeKind::Map:
    case DirectTypeKind::Queue:
        // Empty container: no element/key/value is constructed,
        // so no element Default is required -- Vec[fn(A) -> R],
        // Vec[Arena[T]], and Set[Token] all default empty even
        // when the element has no Default of its own, exactly
        // as the frontend contract admits them (check accepts
        // `Vec[fn() -> Int32].default()`; the carrier-capture
        // release fixtures rebind through it). The type already
        // resolved above, so the header layout and drop are
        // defined, and the builder stores the zero header.
        return true;
    case DirectTypeKind::Array:
        // Elementwise Array: every element is constructed, so the
        // element must be supported outright.
        return default_supported(program, resolved->element_type, active);
    case DirectTypeKind::Choice:
        // `Maybe[T].default()` is `None` for every T (frontend
        // contract fact); a derived user choice has no decided
        // default variant and stays staged.
        return type_base_name(target) == "Maybe";
    case DirectTypeKind::Tuple:
        for (const DirectFieldInfo& field : resolved->fields) {
            if (!default_supported(program, field.type, active)) {
                return false;
            }
        }
        return true;
    case DirectTypeKind::Shape: {
        const LirShape* shape = find_direct_shape(program, type_base_name(target));
        if (shape == nullptr || shape->isViewShape ||
            std::find(shape->derivedContracts.begin(),
                      shape->derivedContracts.end(),
                      "Default") == shape->derivedContracts.end()) {
            return false;
        }
        // A layout cycle through inline fields cannot reach here
        // (the frontend rejects it), but never recurse forever on
        // malformed LIR.
        if (!active.insert(target).second) {
            return false;
        }
        bool supported = true;
        for (const DirectFieldInfo& field : resolved->fields) {
            if (!default_supported(program, field.type, active)) {
                supported = false;
                break;
            }
        }
        active.erase(target);
        return supported;
    }
    default:
        return false;
    }
}

} // namespace

bool direct_default_supported(
    const DirectProgram& program, std::string_view type_text) {
    std::unordered_set<std::string> active;
    return default_supported(
        program, normalize_direct_type(type_text), active);
}

namespace {

bool is_default_method_name(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string member = name.substr(dot + 1);
    return member == "default" || member.rfind("default$mono$", 0) == 0;
}

} // namespace

const LirFunction* direct_handwritten_default(
    const DirectProgram& program, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const LirFunction* found = nullptr;
    for (const LirFunction* function : program.functions) {
        if (function->contractName != "Default" ||
            !function->params.empty() ||
            !is_default_method_name(function->name) ||
            strip_direct_ref(normalize_direct_type(
                function->returnType)) != target) {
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

namespace admission_detail {

// Builtins admitted direct are exactly the families proven native on
// the text path: ownership constructors/accessors,
// sized len/is_empty (Str/String/Span/Vec/Array), String/Vec capacity,
// Vec.literal/Vec.span/Vec.push/Vec.try_push/Vec.pop and
// Array.replace / Vec.replace (any natively resolved element,
// owned drop elements included),
// Str search, f-string expansion over the builtin Show surface,
// and the final Arena[T]/Id[T]
// surface (new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/
// reset/len, owned payloads dropped in reverse order) with the
// identical Pool[T, N] inline-storage surface, and the
// integer checked_*/wrapping_*/saturating_* families.
// The collection capacity family (clear/reserve/try_reserve/
// shrink_to_fit on Vec/Set/Map/Queue, truncate on Vec/Queue;
// D5 ratified 2027-01-01) lowers through the same receiver-
// place rules as push/insert. Registered-but-unlowered
// methods stay rejected.
// Unknown methods on text never reach admission: sema reports
// them with the generic text tutor.
void validate_builtin_call(FunctionContext& context, const LirCallInst& call) {
    const std::string tag = call.builtinTag.value_or(tail_segment(call.callee));
    const std::string method = tail_segment(tag);
    const auto require_result_type = [&](std::string_view expected) {
        if (!direct_types_compatible(call.type, expected)) {
            reject_admission(context.where() + ": builtin '" + tag + "' declares type '" +
                call.type + "' but '" + std::string(expected) + "' is required.");
        }
        require_admitted_type(context, call.type, "builtin result");
    };
    if (tag == "Generic.call" || tag == "Generic.method") {
        // Generic function and method calls at concrete type
        // arguments / receivers were monomorphized before
        // admission (PRD section 22 points 1-2, monomorphize.cpp)
        // and never reach here; an out-of-slice instantiation
        // rejects there by name. This is the backstop for a call
        // that bypassed the transform: reject by name instead of
        // emitting one shared body or dispatching dynamically.
        reject_admission(context.where() + ": builtin '" + tag +
            "' is not supported by the native backend yet: generic "
            "monomorphization lowering instantiates generic calls "
            "before admission, so an uninstantiated generic call "
            "never lowers as one shared body (frontend tracking "
            "only); call a concrete function or method today.");
    }
    if (tag == "Set.default" || tag == "Map.default" ||
        tag == "Queue.default" || tag == "Vec.default") {
        // Container-spelled Default: the same empty-container
        // construction as Default.default with the container as
        // result type. No receiver value and no arguments; a
        // receiver placeholder naming the family itself is the
        // static-call spelling, never a value to drop.
        if (!call.args.empty() ||
            (call.builtinReceiver.has_value() &&
             call.builtinReceiver->text != tag.substr(0, tag.find('.')) &&
             strip_direct_ref(normalize_direct_type(
                 call.builtinReceiver->type)) !=
                 strip_direct_ref(normalize_direct_type(call.type)))) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' takes no receiver value and no arguments.");
        }
        const std::string target =
            strip_direct_ref(normalize_direct_type(call.type));
        const DirectTypeInfo result =
            require_admitted_type(context, target, "builtin result");
        const DirectTypeKind expected_kind = tag == "Set.default"
            ? DirectTypeKind::Set
            : tag == "Map.default" ? DirectTypeKind::Map
            : tag == "Queue.default" ? DirectTypeKind::Queue
                                     : DirectTypeKind::Vec;
        if (result.kind != expected_kind ||
            !direct_default_supported(context.program, target)) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' on type '" + call.type +
                "' is not supported by the native backend yet: "
                "the result must be the matching Set/Map/Queue/"
                "Vec container over natively resolved element/"
                "key/value types; construct it explicitly today.");
        }
        require_result_type(target);
        return;
    }
    if (tag == "Show.show" || tag == "Default.default") {
        // PRD section 22 point 3: the builtin scalar/text surface
        // lowers natively. Show renders exactly as f-string
        // interpolation renders the same value into an owned
        // String, extended to `@derive(Show)` shapes and choices
        // in construction form (format decided 2026-12-23:
        // `Point { x: 1, y: 2 }`, `ok(1)`, `none`, fields and
        // payloads recursing through their own Show with no extra
        // quoting), containers (`Vec`/`Array`/`Span` as
        // `[element, ...]`, `Range` as `start..end`), hand-written
        // Show dispatch, and ArenaError variant names; Default is
        // the zero initial value (0, 0.0,
        // false, '\0', empty text, Unit), extended field-by-field
        // to `@derive(Default)` shapes and containers (empty Vec,
        // elementwise Array, None Maybe) whose value is already
        // pinned by the frontend contract facts. Derived choice
        // Default is rejected by design (decided 2026-12-23: no
        // variant is chosen for the programmer, not even the
        // first); hand-written Default dispatch (a derived
        // field, a container element, a `T: Default` bound
        // instantiation, generic impls at concrete arguments)
        // lowers the same way hand-written Show dispatch does;
        // Set/Map/Queue, view, closure, and uninstantiated
        // generic-parameter Show/Default and ArenaError
        // Default stay staged by name, while Id/Arena/Pool
        // Show/Default is rejected by design with its own
        // tutor (no_show_default_design_hint). A hand-written
        // contract method called directly still lowers as an
        // ordinary method call and never reaches this tag; this
        // tag reaches it only through a bound, a derived
        // field/payload, a container element, or an f-string.
        // Set/Map/Queue Default is the empty container (the
        // element/key/value contract mirrors Vec); their Show
        // stays staged by name above.
        const bool show = tag == "Show.show";
        if (!call.args.empty()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' takes no arguments, got " +
                std::to_string(call.args.size()) + ".");
        }
        if (show) {
            if (!call.builtinReceiver.has_value()) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' has no explicit receiver value.");
            }
            const LirValue& receiver = *call.builtinReceiver;
            const std::string stripped =
                strip_direct_ref(normalize_direct_type(receiver.type));
            const std::string blocker =
                direct_show_blocker(context.program, receiver.type);
            if (!blocker.empty()) {
                if (const std::string design =
                        no_show_default_design_hint(blocker, "Show");
                    !design.empty()) {
                    reject_admission(context.where() + ": builtin '" +
                                     tag + "' on type '" +
                                     receiver.type +
                                     "' is rejected by design: " +
                                     design);
                }
                reject_admission(context.where() + ": builtin '" + tag +
                    "' on type '" + receiver.type +
                    "' is not supported by the native backend yet: "
                    "Show on '" + blocker + "' is staged; only "
                    "builtin scalar/text/Unit Show, `@derive(Show)` "
                    "shape/choice Show (construction form, recursing "
                    "through field/payload/element Show), container "
                    "(`Vec`/`Array`/`Span`/`Range`) Show, "
                    "hand-written Show dispatch, Anchor "
                    "(`Anchor.new(payload)`), and ArenaError "
                    "Show lowers natively today; Set/Map/Queue, "
"view, closure, and "
                    "uninstantiated generic-parameter Show lowering "
                    "is staged (frontend tracking only); show a "
                    "field or element that lowers today, or wrap "
                    "the value in a shape with its own "
                    "`implements ... with Show` block today.");
            }
            if (stripped == "Char" &&
                parse_integer_literal_value(receiver.text).has_value()) {
                // A Char literal carries its codepoint as decimal
                // text, as in f-string admission; check the scalar
                // range instead of reading it as an integer literal.
                const auto literal = parse_integer_literal_value(receiver.text);
                const unsigned long codepoint =
                    literal->negative ? 0x110000UL : std::stoul(literal->magnitude);
                if (codepoint > 0x10FFFF ||
                    (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
                    reject_admission(context.where() + ": builtin '" + tag +
                        "' Char literal '" + receiver.text +
                        "' is not a Unicode scalar value.");
                }
            } else {
                validate_value(context, receiver, "", "Show.show receiver");
            }
            require_result_type("String");
            return;
        }
        const std::string target = strip_direct_ref(normalize_direct_type(call.type));
        if (!direct_default_supported(context.program, target)) {
            const LirChoice* choice =
                find_direct_choice(context.program, type_base_name(target));
            const bool derived_choice = choice != nullptr &&
                std::find(choice->derivedContracts.begin(),
                          choice->derivedContracts.end(),
                          "Default") != choice->derivedContracts.end();
            if (derived_choice) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' on type '" + call.type +
                    "' is rejected by design: `@derive(Default)` on "
                    "a choice chooses no variant for you, not even "
                    "the first; construct the variant you mean, or "
                    "write `implements " + choice->name +
                    " with Default { ... }` by hand and return that "
                    "variant from `default()`.");
            }
            if (const std::string design =
                    no_show_default_design_hint(target, "Default");
                !design.empty()) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' on type '" + call.type +
                    "' is rejected by design: " + design);
            }
            reject_admission(context.where() + ": builtin '" + tag +
                "' on type '" + call.type +
                "' is not supported by the native backend yet: only "
                "builtin scalar/text/Unit, container (empty "
                "Vec/Set/Map/Queue, elementwise Array, None "
                "Maybe), `@derive(Default)` shape, and "
                "hand-written `implements ... with Default` "
                "dispatch Default lowers natively today; view, "
                "Anchor/closure, and uninstantiated "
                "generic-parameter Default "
                "lowering is staged (frontend tracking only); "
                "construct the value explicitly, or write the "
                "method by hand in an "
                "`implements ... with Default` block today.");
        }
        require_result_type(target);
        return;
    }
    if (tag == "Array.replace" || tag == "Vec.replace") {
        // PRD section 22 point 5: replace(index, value) swaps the
        // element and returns the old one, bounds-checked in every
        // mode by the preceding LIR bounds check. The load/store
        // swap is the whole transfer for every element type: the
        // old element moves to the caller (who drops it), the new
        // value moves in, and neither is dropped here. Both admit
        // any natively resolved element, owned included.
        if (!call.builtinReceiver.has_value()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' has no explicit receiver value.");
        }
        const LirValue& receiver = *call.builtinReceiver;
        const DirectTypeInfo receiver_type =
            require_admitted_type(context, receiver.type, "builtin receiver");
        const auto collection = resolve_direct_type(
            context.program, strip_direct_ref(receiver_type.normalized));
        const DirectTypeKind expected_kind = tag == "Array.replace"
            ? DirectTypeKind::Array
            : DirectTypeKind::Vec;
        if (!collection.has_value() || collection->kind != expected_kind) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not " +
                (tag == "Array.replace"
                     ? "Array[T, N] over a natively resolved element."
                     : "Vec[T] over a natively resolved element."));
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        // Mutable place, mirroring index store: a shared ref is
        // read-only. An Array swap must reach the owner's storage,
        // so the receiver is a stack object or an address/ref mut
        // parameter; a by-value copy would lose the swap. A Vec
        // header copy still points at the owner's heap elements
        // and the header is never rewritten, so any admitted Vec
        // definition (field projection included) is a real place.
        const std::string receiver_type_text = normalize_direct_type(receiver.type);
        if (starts_with(receiver_type_text, "ref ") &&
            !starts_with(receiver_type_text, "ref mut ")) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' through a shared ref" + receiver_display(receiver.text) +
                " is not supported by the native backend yet.");
        }
        if (collection->kind == DirectTypeKind::Array) {
            const std::string identity =
                binding_identity(receiver.bindingKey, receiver.text);
            const auto definition = lookup_definition(context, identity);
            if (!definition.has_value() ||
                (definition->kind != Definition::Kind::Object &&
                 definition->kind != Definition::Kind::Param &&
                 !definition->is_address) ||
                (definition->kind == Definition::Kind::Param &&
                 !definition->is_address &&
                 receiver_type_text.rfind("ref mut ", 0) != 0)) {
                reject_admission(context.where() + ": builtin '" + tag + "' receiver" +
                    receiver_display(receiver.text) +
                    " does not resolve to a stack object or address "
                    "parameter (a by-value copy would lose the swap).");
            }
        }
        if (call.args.size() != 2) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' takes 2 arguments, got " +
                std::to_string(call.args.size()) + ".");
        }
        validate_value(context, call.args[0], "USize", tag + " index");
        validate_value(context, call.args[1], collection->element_type, tag + " value");
        require_result_type(collection->element_type);
        return;
    }
    if (tag == "FString.format") {
        // F-string expansion (PRD section 22 point 11): literal
        // segments arrive as Str values, interpolated values keep
        // their own types, and the result is an owned String. The
        // admitted subset is the native Show surface
        // (direct_show_supported): builtin scalar/text/Unit,
        // `@derive(Show)` shapes and choices in construction
        // form, containers, hand-written Show dispatch, and
        // ArenaError. Interpolation borrows each value, so an
        // owned String argument is read, never dropped here;
        // owned temporaries are dropped by MIR after the call.
        require_result_type("String");
        for (const LirValue& arg : call.args) {
            const std::string stripped =
                strip_direct_ref(normalize_direct_type(arg.type));
            const std::string blocker = is_literal_type_name(arg.type)
                ? std::string{}
                : direct_show_blocker(context.program, arg.type);
            if (!blocker.empty()) {
                if (const std::string design =
                        no_show_default_design_hint(blocker, "Show");
                    !design.empty()) {
                    reject_admission(
                        context.where() +
                        ": builtin 'FString.format' interpolation "
                        "of type '" +
                        arg.type + "' is rejected by design: " +
                        design);
                }
                reject_admission(context.where() + ": builtin 'FString.format' "
                    "interpolation of type '" + arg.type +
                    "' is not supported by the native backend yet: "
                    "Show on '" + blocker + "' is staged; only "
                    "builtin scalar/text/Unit Show, `@derive(Show)` "
                    "shape/choice Show, container "
                    "(`Vec`/`Array`/`Span`/`Range`) Show, "
                    "hand-written Show dispatch, Anchor "
                    "(`Anchor.new(payload)`), and ArenaError "
                    "Show lowers natively today; Set/Map/Queue, "
"view, closure, and "
                    "uninstantiated generic-parameter Show lowering "
                    "is staged (frontend tracking only); "
                    "interpolate a field or element that lowers "
                    "today, or wrap the value in a shape with its "
                    "own `implements ... with Show` block today.");
            }
            if (stripped == "Char" &&
                parse_integer_literal_value(arg.text).has_value()) {
                // A Char literal carries its codepoint as decimal
                // text; validate_value would read it as an integer
                // literal. Admission still checks the scalar range.
                const auto literal = parse_integer_literal_value(arg.text);
                if (literal->negative ||
                    !integer_literal_fits_type(*literal, "UInt32")) {
                    reject_admission(context.where() + ": f-string interpolation "
                        "Char literal '" + arg.text +
                        "' is not a Unicode scalar value.");
                }
                const unsigned long codepoint = std::stoul(literal->magnitude);
                if (codepoint > 0x10FFFF ||
                    (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
                    reject_admission(context.where() + ": f-string interpolation "
                        "Char literal '" + arg.text +
                        "' is not a Unicode scalar value.");
                }
                continue;
            }
            // Empty expected type: literals take their default
            // (Int32/Float64), named values their declared type.
            validate_value(context, arg, "", "f-string interpolation");
        }
        return;
    }
    if (tag.rfind("Closure.", 0) == 0) {
        validate_closure_builtin(context, call, tag);
        return;
    }
    {
        // Integer overflow families (PRD section 22 point 13):
        // "<Type>.checked_add" / wrapping_* / saturating_* over
        // add/sub/mul/div/rem (one same-type argument) and neg
        // (no argument). checked_* returns Maybe[T]; the others T.
        const std::size_t dot = tag.rfind('.');
        if (dot != std::string::npos) {
            const std::string type_text = tag.substr(0, dot);
            const std::string method_name = tag.substr(dot + 1);
            const std::size_t underscore = method_name.find('_');
            const std::string family = underscore == std::string::npos
                ? ""
                : method_name.substr(0, underscore);
            const std::string op = underscore == std::string::npos
                ? ""
                : method_name.substr(underscore + 1);
            const bool is_family = family == "checked" || family == "wrapping" ||
                family == "saturating";
            const bool is_op = op == "add" || op == "sub" || op == "mul" ||
                op == "div" || op == "rem" || op == "neg";
            if (is_family && is_op &&
                (is_signed_direct_integer_type(type_text) ||
                 is_unsigned_direct_integer_type(type_text))) {
                const LirValue* receiver = nullptr;
                std::size_t arg_offset = 0;
                if (call.builtinReceiver.has_value()) {
                    receiver = &*call.builtinReceiver;
                } else if (!call.args.empty()) {
                    receiver = &call.args.front();
                    arg_offset = 1;
                }
                const std::size_t expected_args =
                    arg_offset + (op == "neg" ? 0 : 1);
                if (receiver == nullptr || call.args.size() != expected_args) {
                    reject_admission(context.where() + ": builtin '" + tag +
                        "' takes " + std::to_string(op == "neg" ? 0 : 1) +
                        (op == "neg" ? " arguments" : " argument") +
                        " besides its receiver, got " +
                        std::to_string(call.args.size()) + " argument(s) total.");
                }
                if (receiver->type == "integer literal") {
                    validate_value(
                        context, *receiver, type_text, tag + " receiver");
                } else {
                    if (strip_direct_ref(normalize_direct_type(receiver->type)) !=
                        type_text) {
                        reject_admission(context.where() + ": builtin '" + tag +
                            "' receiver type '" + receiver->type +
                            "' does not match the builtin receiver type '" +
                            type_text + "'.");
                    }
                    validate_value(
                        context, *receiver, receiver->type, tag + " receiver");
                }
                if (op != "neg") {
                    validate_value(
                        context, call.args[arg_offset], type_text,
                        tag + " argument");
                }
                require_result_type(
                    family == "checked" ? "Maybe[" + type_text + "]" : type_text);
                return;
            }
        }
    }
    {
        // Safe integer conversion `x.to[T]()` (PRD section 22
        // point 13): tag `<Source>.to[<Target>]`, both integer
        // types, no arguments, result `Maybe[Target]` (None when
        // the value does not fit, in every mode).
        const std::size_t dot = tag.rfind(".to[");
        if (dot != std::string::npos && tag.ends_with("]")) {
            const std::string source_type = tag.substr(0, dot);
            const std::string target_type =
                tag.substr(dot + 4, tag.size() - dot - 5);
            const bool integer_pair =
                (is_signed_direct_integer_type(source_type) ||
                 is_unsigned_direct_integer_type(source_type)) &&
                (is_signed_direct_integer_type(target_type) ||
                 is_unsigned_direct_integer_type(target_type));
            if (!integer_pair) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' is not an integer-to-integer safe conversion "
                    "supported by the native backend yet.");
            }
            if (!call.builtinReceiver.has_value() || !call.args.empty()) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' takes no arguments besides its receiver, got " +
                    std::to_string(call.args.size()) + ".");
            }
            const LirValue& receiver = *call.builtinReceiver;
            if (receiver.type == "integer literal") {
                validate_value(context, receiver, source_type, tag + " receiver");
            } else {
                if (strip_direct_ref(normalize_direct_type(receiver.type)) !=
                    source_type) {
                    reject_admission(context.where() + ": builtin '" + tag +
                        "' receiver type '" + receiver.type +
                        "' does not match the builtin receiver type '" +
                        source_type + "'.");
                }
                validate_value(context, receiver, receiver.type, tag + " receiver");
            }
            require_result_type("Maybe[" + target_type + "]");
            return;
        }
    }
    if (tag == "Char.from") {
        if (call.builtinReceiver.has_value() || call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin 'Char.from' must take exactly one UInt32 argument.");
        }
        validate_value(context, call.args.front(), "UInt32", "Char.from argument");
        require_result_type("Maybe[Char]");
        return;
    }
    if (tag == "Hash.hash" || tag == "Equal.equal") {
        // Key contract (Set/Map): builtin integers/Bool/Char/
        // USize/Str/String/Unit structural, `@derive(Hash)` /
        // `@derive(Equal)` shape fieldwise, hand-written
        // `implements ... with Hash` / `with Equal` dispatched
        // to its method. Anything else rejects by name here,
        // exactly as Show/Default do, instead of hashing or
        // comparing storage the contract does not define.
        const bool hash = tag == "Hash.hash";
        if (!call.builtinReceiver.has_value()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' has no explicit receiver value.");
        }
        const LirValue& receiver = *call.builtinReceiver;
        const std::string target =
            strip_direct_ref(normalize_direct_type(receiver.type));
        const std::string blocker = hash
            ? direct_hash_blocker(context.program, target)
            : direct_equal_blocker(context.program, target);
        if (!blocker.empty()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' on type '" + receiver.type +
                "' is not supported by the native backend yet: " +
                (hash ? "Hash" : "Equal") + " on '" + blocker +
                "' is staged; only builtin integer/Bool/Char/"
                "USize/Str/String/Unit, `@derive(" +
                (hash ? "Hash" : "Equal") +
                ")` shape (fieldwise), and hand-written "
                "`implements ... with " + (hash ? "Hash" : "Equal") +
                "` dispatch lowers natively today; derive or "
                "implement the contract for '" + blocker +
                "', or key the Set/Map by a type that already "
                "has it today.");
        }
        validate_value(context, receiver, receiver.type, tag + " receiver");
        if (hash) {
            if (!call.args.empty()) {
                reject_admission(context.where() +
                    ": builtin 'Hash.hash' takes no arguments, got " +
                    std::to_string(call.args.size()) + ".");
            }
            require_result_type("UInt64");
        } else {
            if (call.args.size() != 1) {
                reject_admission(context.where() +
                    ": builtin 'Equal.equal' takes 1 argument, got " +
                    std::to_string(call.args.size()) + ".");
            }
            validate_value(
                context, call.args.front(), "ref " + target,
                "Equal.equal argument");
            require_result_type("Bool");
        }
        return;
    }
    if (tag == "Set.literal" || tag == "Map.literal" ||
        tag == "Set.insert" || tag == "Set.contains" ||
        tag == "Set.remove" || tag == "Map.insert" ||
        tag == "Map.get" || tag == "Map.get_mut" ||
        tag == "Map.contains" ||
        tag == "Map.remove" || tag == "Queue.push" ||
        tag == "Queue.try_push" || tag == "Queue.pop" ||
        tag == "Set.clear" || tag == "Set.reserve" ||
        tag == "Set.try_reserve" || tag == "Set.shrink_to_fit" ||
        tag == "Map.clear" || tag == "Map.reserve" ||
        tag == "Map.try_reserve" || tag == "Map.shrink_to_fit" ||
        tag == "Queue.clear" || tag == "Queue.reserve" ||
        tag == "Queue.try_reserve" || tag == "Queue.shrink_to_fit" ||
        tag == "Queue.truncate") {
        // Buffer containers (insertion order, hash-filtered
        // search with equality deciding): Set[T] stores T,
        // Map[K, V] stores Tuple[K, V] pairs, Queue[T] stores
        // T, all in the Vec {ptr, len, cap} header. Literal
        // duplicates keep the first occurrence and its
        // position; the dropped duplicate is dropped exactly
        // once by the builder. Map.literal arguments are
        // Tuple[K, V] pairs; an alternating key, value, ...
        // argument list is accepted as the same literal, and
        // Map.insert likewise takes (key, value) or one pair.
        const bool is_set = starts_with(tag, "Set.");
        const bool is_map = starts_with(tag, "Map.");
        const DirectTypeKind expected_kind = is_set
            ? DirectTypeKind::Set
            : is_map ? DirectTypeKind::Map : DirectTypeKind::Queue;
        const auto require_key_contract = [&](const std::string& key_type) {
            const std::string hash_blocker =
                direct_hash_blocker(context.program, key_type);
            const std::string equal_blocker =
                direct_equal_blocker(context.program, key_type);
            const std::string& blocker =
                hash_blocker.empty() ? equal_blocker : hash_blocker;
            if (!blocker.empty()) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' key type '" + key_type +
                    "' is not supported by the native backend yet: " +
                    (hash_blocker.empty() ? "Equal" : "Hash") +
                    " on '" + blocker +
                    "' is staged; a Set element / Map key needs "
                    "Hash and Equal (builtin integer/Bool/Char/"
                    "USize/Str/String/Unit, `@derive(Hash, Equal)` "
                    "shape fieldwise, or hand-written "
                    "`implements ... with Hash` and `with Equal`); "
                    "derive or implement both for '" + blocker +
                    "', or key by a type that already has them "
                    "today.");
            }
        };
        const auto pair_form = [&](const DirectTypeInfo& container) {
            // True when every argument is one Tuple[K, V] pair.
            if (call.args.empty()) {
                return true;
            }
            for (const LirValue& arg : call.args) {
                if (strip_direct_ref(normalize_direct_type(arg.type)) !=
                    container.element_type) {
                    return false;
                }
            }
            return true;
        };
        if (method == "literal") {
            if (call.builtinReceiver.has_value()) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' must not have a receiver value.");
            }
            const DirectTypeInfo result =
                require_admitted_type(context, call.type, "builtin result");
            if (result.kind != expected_kind) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' result type '" + call.type + "' is not " +
                    (is_set ? "Set[T] over a natively resolved element."
                            : "Map[K, V] over natively resolved key/value."));
            }
            require_key_contract(is_set ? result.element_type
                                        : result.key_type);
            if (is_set) {
                for (const LirValue& arg : call.args) {
                    validate_value(
                        context, arg, result.element_type,
                        "Set.literal element");
                }
            } else if (pair_form(result)) {
                for (const LirValue& arg : call.args) {
                    validate_value(
                        context, arg, result.element_type,
                        "Map.literal pair");
                }
            } else {
                if (call.args.size() % 2 != 0) {
                    reject_admission(context.where() +
                        ": builtin 'Map.literal' takes Tuple[K, V] "
                        "pair arguments or alternating key, value "
                        "arguments, got " +
                        std::to_string(call.args.size()) +
                        " argument(s) that are neither.");
                }
                for (std::size_t i = 0; i < call.args.size(); ++i) {
                    validate_value(
                        context, call.args[i],
                        i % 2 == 0 ? result.key_type : result.value_type,
                        i % 2 == 0 ? "Map.literal key"
                                   : "Map.literal value");
                }
            }
            return;
        }
        if (!call.builtinReceiver.has_value()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' has no explicit receiver value.");
        }
        const LirValue& receiver = *call.builtinReceiver;
        const DirectTypeInfo receiver_type =
            require_admitted_type(context, receiver.type, "builtin receiver");
        const auto container = resolve_direct_type(
            context.program, strip_direct_ref(receiver_type.normalized));
        if (!container.has_value() || container->kind != expected_kind) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' receiver type '" + receiver.type + "' is not " +
                (is_set ? "Set[T] over a natively resolved element."
                 : is_map ? "Map[K, V] over natively resolved key/value."
                          : "Queue[T] over a natively resolved element."));
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        // Queue needs no key contract; Set element and Map key
        // do, for every searching operation.
        if (is_set || is_map) {
            require_key_contract(is_set ? container->element_type
                                        : container->key_type);
        }
        const bool mutating = method == "insert" || method == "remove" ||
            method == "push" || method == "try_push" ||
            method == "pop" || method == "clear" ||
            method == "truncate" || method == "reserve" ||
            method == "try_reserve" || method == "shrink_to_fit";
        // `Map.get_mut` writes no header (the value slot lives
        // in the owner's buffer), so an owned `var` receiver
        // (plain Map type, like insert) and a projection
        // receiver whose header was loaded by value both name
        // the stored value exactly; but the borrow it hands
        // out is exclusive, so a shared-ref receiver must
        // never reach the builder even if sema were bypassed.
        if (tag == "Map.get_mut") {
            const std::string receiver_type_text =
                normalize_direct_type(receiver.type);
            if (starts_with(receiver_type_text, "ref ") &&
                !starts_with(receiver_type_text, "ref mut ")) {
                reject_admission(context.where() + ": builtin 'Map.get_mut' "
                    "receiver" + receiver_display(receiver.text) +
                    " is a shared `ref` Map, not a mutable one; "
                    "bind the Map to a `var` or pass `ref mut` so "
                    "the exclusive value borrow reaches the owner.");
            }
        }
        if (mutating) {
            // Growth/removal writes the buffer header back into
            // the owner slot, mirroring Vec.push: the receiver
            // must resolve to a real address, never a by-value
            // copy (which would lose the change and free the
            // old buffer twice) and never through a shared ref.
            const std::string receiver_type_text =
                normalize_direct_type(receiver.type);
            if (starts_with(receiver_type_text, "ref ") &&
                !starts_with(receiver_type_text, "ref mut ")) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' through a shared ref" + receiver_display(receiver.text) +
                    " is not supported by the native backend yet.");
            }
            const std::string identity =
                binding_identity(receiver.bindingKey, receiver.text);
            const auto definition = lookup_definition(context, identity);
            if (!definition.has_value() ||
                (definition->kind != Definition::Kind::Object &&
                 !definition->is_address)) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' receiver" + receiver_display(receiver.text) +
                    " does not resolve to a mutable " +
                    (is_set ? "Set" : is_map ? "Map" : "Queue") +
                    " place; bind it to a `var` or pass `ref mut` "
                    "so the change reaches the owner.");
            }
        }
        const std::string key_type =
            is_map ? container->key_type : container->element_type;
        if (tag == "Queue.push") {
            if (call.args.size() != 1) {
                reject_admission(context.where() +
                    ": builtin 'Queue.push' takes 1 argument, got " +
                    std::to_string(call.args.size()) + ".");
            }
            validate_value(
                context, call.args.front(), container->element_type,
                "Queue.push argument");
            require_result_type("Unit");
            return;
        }
        if (tag == "Queue.try_push") {
            if (call.args.size() != 1) {
                reject_admission(context.where() +
                    ": builtin 'Queue.try_push' takes 1 argument, got " +
                    std::to_string(call.args.size()) + ".");
            }
            validate_value(
                context, call.args.front(), container->element_type,
                "Queue.try_push argument");
            require_result_type("Maybe[" + container->element_type + "]");
            return;
        }
        if (tag == "Queue.pop") {
            if (!call.args.empty()) {
                reject_admission(context.where() +
                    ": builtin 'Queue.pop' takes no arguments, got " +
                    std::to_string(call.args.size()) + ".");
            }
            require_result_type("Maybe[" + container->element_type + "]");
            return;
        }
        if (tag == "Set.insert") {
            if (call.args.size() != 1) {
                reject_admission(context.where() +
                    ": builtin 'Set.insert' takes 1 argument, got " +
                    std::to_string(call.args.size()) + ".");
            }
            validate_value(
                context, call.args.front(), container->element_type,
                "Set.insert argument");
            require_result_type("Bool");
            return;
        }
        if (tag == "Map.insert") {
            if (call.args.size() == 1 &&
                strip_direct_ref(normalize_direct_type(
                    call.args.front().type)) == container->element_type) {
                validate_value(
                    context, call.args.front(), container->element_type,
                    "Map.insert pair");
            } else if (call.args.size() == 2) {
                validate_value(
                    context, call.args[0], container->key_type,
                    "Map.insert key");
                validate_value(
                    context, call.args[1], container->value_type,
                    "Map.insert value");
            } else {
                reject_admission(context.where() +
                    ": builtin 'Map.insert' takes a key and a value "
                    "(or one Tuple[K, V] pair), got " +
                    std::to_string(call.args.size()) + " argument(s).");
            }
            require_result_type("Maybe[" + container->value_type + "]");
            return;
        }
        if (method == "clear" || method == "shrink_to_fit") {
            if (!call.args.empty()) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' takes no arguments, got " +
                    std::to_string(call.args.size()) + ".");
            }
            require_result_type("Unit");
            return;
        }
        if (method == "reserve" || method == "try_reserve" ||
            method == "truncate") {
            if (call.args.size() != 1) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' takes 1 argument, got " +
                    std::to_string(call.args.size()) + ".");
            }
            validate_value(
                context, call.args.front(), "USize", tag + " argument");
            require_result_type(
                method == "try_reserve" ? "Maybe[Unit]" : "Unit");
            return;
        }
        // Searching reads/removals borrow the key: contains and
        // remove on Set/Map, get/get_mut on Map.
        if (call.args.size() != 1) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' takes 1 argument, got " +
                std::to_string(call.args.size()) + ".");
        }
        validate_value(
            context, call.args.front(), "ref " + key_type,
            tag + " argument");
        if (method == "contains") {
            require_result_type("Bool");
        } else if (tag == "Map.get") {
            require_result_type("Maybe[ref " + container->value_type + "]");
        } else if (tag == "Map.get_mut") {
            require_result_type(
                "Maybe[ref mut " + container->value_type + "]");
        } else if (tag == "Map.remove") {
            require_result_type("Maybe[" + container->value_type + "]");
        } else {
            require_result_type("Bool"); // Set.remove
        }
        return;
    }
    if (tag == "Vec.literal") {
        if (call.builtinReceiver.has_value()) {
            reject_admission(context.where() +
                ": builtin 'Vec.literal' must not have a receiver value.");
        }
        const DirectTypeInfo result = require_admitted_type(context, call.type, "builtin result");
        if (result.kind != DirectTypeKind::Vec) {
            reject_admission(context.where() + ": builtin 'Vec.literal' result type '" +
                call.type + "' is not a Vec over a natively resolved element.");
        }
        for (const LirValue& arg : call.args) {
            validate_value(context, arg, result.element_type, "Vec.literal element");
        }
        return;
    }
    if (tag == "Vec.push" || tag == "Vec.try_push" || tag == "Vec.pop" ||
        tag == "Vec.clear" || tag == "Vec.truncate" ||
        tag == "Vec.reserve" || tag == "Vec.try_reserve" ||
        tag == "Vec.shrink_to_fit") {
        if (!call.builtinReceiver.has_value()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' has no explicit receiver value.");
        }
        const LirValue& vec_receiver = *call.builtinReceiver;
        const DirectTypeInfo vec_receiver_type =
            require_admitted_type(context, vec_receiver.type, "builtin receiver");
        const auto vec = resolve_direct_type(
            context.program, strip_direct_ref(vec_receiver_type.normalized));
        if (!vec.has_value() || vec->kind != DirectTypeKind::Vec) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                vec_receiver.type + "' is not a Vec over a natively resolved element.");
        }
        validate_value(context, vec_receiver, vec_receiver.type, "builtin receiver");
        // Growth writes the buffer header back into the owner slot, so
        // the receiver must resolve to a real address: a stack object,
        // an address parameter, or an address identity (field place,
        // Arena.get_mut result). A by-value copy would lose the growth
        // and free the old buffer twice.
        const std::string identity =
            binding_identity(vec_receiver.bindingKey, vec_receiver.text);
        const auto definition = lookup_definition(context, identity);
        if (!definition.has_value() ||
            (definition->kind != Definition::Kind::Object &&
             !definition->is_address)) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver" +
                receiver_display(vec_receiver.text) +
                " does not resolve to a mutable Vec place; bind the Vec to a "
                "`var` or pass `ref mut` so growth reaches the owner.");
        }
        const std::size_t expected_args =
            (tag == "Vec.pop" || tag == "Vec.clear" ||
             tag == "Vec.shrink_to_fit")
                ? 0
                : 1;
        if (call.args.size() != expected_args) {
            reject_admission(context.where() + ": builtin '" + tag + "' takes " +
                std::to_string(expected_args) +
                (expected_args == 1 ? " argument, got " : " arguments, got ") +
                std::to_string(call.args.size()) + ".");
        }
        if (tag == "Vec.push") {
            validate_value(context, call.args.front(), vec->element_type, tag + " argument");
            require_result_type("Unit");
        } else if (tag == "Vec.clear" || tag == "Vec.shrink_to_fit") {
            require_result_type("Unit");
        } else if (tag == "Vec.truncate" || tag == "Vec.reserve" ||
                   tag == "Vec.try_reserve") {
            validate_value(context, call.args.front(), "USize", tag + " argument");
            require_result_type(
                tag == "Vec.try_reserve" ? "Maybe[Unit]" : "Unit");
        } else {
            if (tag == "Vec.try_push") {
                validate_value(context, call.args.front(), vec->element_type, tag + " argument");
            }
            require_result_type("Maybe[" + vec->element_type + "]");
        }
        return;
    }
    if (tag == "Anchor.new") {
        if (call.builtinReceiver.has_value() || call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin 'Anchor.new' must take exactly one argument.");
        }
        const DirectTypeInfo result = require_admitted_type(context, call.type, "builtin result");
        if (result.kind != DirectTypeKind::Anchor) {
            reject_admission(context.where() + ": builtin 'Anchor.new' result type '" +
                call.type + "' is not Anchor[T].");
        }
        validate_value(context, call.args.front(), result.element_type, "Anchor.new argument");
        return;
    }
    if (tag == "Arena.new" || tag == "Pool.new") {
        if (call.builtinReceiver.has_value() || !call.args.empty()) {
            reject_admission(context.where() +
                ": builtin '" + tag + "' must take exactly zero arguments.");
        }
        const DirectTypeInfo result =
            require_admitted_type(context, call.type, "builtin result");
        const DirectTypeKind expected_kind = tag == "Arena.new"
            ? DirectTypeKind::Arena
            : DirectTypeKind::Pool;
        if (result.kind != expected_kind) {
            reject_admission(context.where() + ": builtin '" + tag + "' result type '" +
                call.type + "' is not " +
                (tag == "Arena.new" ? "Arena[T]." : "Pool[T, N]."));
        }
        return;
    }
    if (tag == "Pool.take") {
        // Static take (ratified design decision): receiver must be a static
        // Pool declaration; result is the one exclusive ref mut
        // handle. A second take panics in the builder's atomic
        // flag claim, in every mode.
        if (!call.builtinReceiver.has_value() || !call.args.empty()) {
            reject_admission(context.where() +
                ": builtin 'Pool.take' must take exactly zero arguments "
                "on a static pool receiver.");
        }
        const LirValue& receiver = *call.builtinReceiver;
        const DirectTypeInfo receiver_type =
            require_admitted_type(context, receiver.type, "builtin receiver");
        const auto pool = resolve_direct_type(
            context.program, strip_direct_ref(receiver_type.normalized));
        if (!pool.has_value() || pool->kind != DirectTypeKind::Pool) {
            reject_admission(context.where() +
                ": builtin 'Pool.take' receiver type '" + receiver.type +
                "' is not Pool[T, N].");
        }
        const LirStatic* static_decl = find_direct_static(
            context.program, context.function.moduleName, receiver.text);
        if (static_decl == nullptr ||
            normalize_direct_type(static_decl->type) !=
                strip_direct_ref(receiver_type.normalized)) {
            reject_admission(context.where() +
                ": builtin 'Pool.take' receiver" + receiver_display(receiver.text) +
                " is not a static pool; take() is only for a static "
                "whose type has mutating methods.");
        }
        require_result_type("ref mut " + strip_direct_ref(receiver_type.normalized));
        return;
    }
    // Arena[T] heap and Pool[T, N] inline share the identical
    // seven-method API plus len (Arena revision); admission checks
    // the same signatures for both families.
    if (tag == "Arena.alloc" || tag == "Arena.try_alloc" ||
        tag == "Arena.get" || tag == "Arena.get_mut" ||
        tag == "Arena.try_get" || tag == "Arena.try_get_mut" ||
        tag == "Arena.reset" || tag == "Arena.len" ||
        tag == "Pool.alloc" || tag == "Pool.try_alloc" ||
        tag == "Pool.get" || tag == "Pool.get_mut" ||
        tag == "Pool.try_get" || tag == "Pool.try_get_mut" ||
        tag == "Pool.reset" || tag == "Pool.len") {
        const bool is_pool = starts_with(tag, "Pool.");
        if (!call.builtinReceiver.has_value()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' has no explicit receiver value.");
        }
        const LirValue& arena_receiver = *call.builtinReceiver;
        const DirectTypeInfo arena_receiver_type =
            require_admitted_type(context, arena_receiver.type, "builtin receiver");
        const auto arena = resolve_direct_type(
            context.program, strip_direct_ref(arena_receiver_type.normalized));
        const DirectTypeKind expected_kind = is_pool
            ? DirectTypeKind::Pool
            : DirectTypeKind::Arena;
        if (!arena.has_value() || arena->kind != expected_kind) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                arena_receiver.type + "' is not " +
                (is_pool ? "Pool[T, N]." : "Arena[T]."));
        }
        validate_value(context, arena_receiver, arena_receiver.type, "builtin receiver");
        if (is_pool) {
            // Inline storage lives inside the owner value, so a
            // mutating method needs the owner's real address:
            // alloc/reset write len/generation, get_mut returns a
            // ref mut into the owner's slots. A by-value copy would
            // mutate a detached snapshot, so the receiver must
            // resolve to a stack object or an address identity
            // (field place, ref mut parameter, Arena.get result,
            // Pool payload binding), mirroring Vec.push. Read-only
            // methods (len/get/try_get) may read a snapshot copy
            // (index/field projection); the returned shared ref
            // cannot write through it. Mutating methods through a
            // shared ref are read-only, mirroring Array.replace.
            const bool mutating = method == "alloc" || method == "try_alloc" ||
                method == "get_mut" || method == "try_get_mut" ||
                method == "reset";
            const std::string identity =
                binding_identity(arena_receiver.bindingKey, arena_receiver.text);
            const auto definition = lookup_definition(context, identity);
            if (mutating && (!definition.has_value() ||
                (definition->kind != Definition::Kind::Object &&
                 !definition->is_address))) {
                reject_admission(context.where() + ": builtin '" + tag + "' receiver" +
                    receiver_display(arena_receiver.text) +
                    " does not resolve to a Pool place; bind the Pool to a "
                    "`var` or pass `ref mut` so the inline storage "
                    "reaches the owner.");
            }
            const std::string receiver_type_text =
                normalize_direct_type(arena_receiver.type);
            if (mutating && starts_with(receiver_type_text, "ref ") &&
                !starts_with(receiver_type_text, "ref mut ")) {
                reject_admission(context.where() + ": builtin '" + tag +
                    "' through a shared ref" + receiver_display(arena_receiver.text) +
                    " is not supported by the native backend yet.");
            }
        }
        const std::string payload_type = arena->element_type;
        const std::string id_type = "Id[" + payload_type + "]";
        if (method == "reset" || method == "len") {
            if (!call.args.empty()) {
                reject_admission(context.where() +
                    ": builtin '" + tag + "' takes no arguments, got " +
                    std::to_string(call.args.size()) + ".");
            }
            require_result_type(method == "reset" ? "Unit" : "USize");
            return;
        }
        if (call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin '" + tag + "' takes 1 argument, got " +
                std::to_string(call.args.size()) + ".");
        }
        if (method == "alloc" || method == "try_alloc") {
            validate_value(context, call.args.front(), payload_type, tag + " argument");
            require_result_type(
                method == "alloc" ? id_type : "Maybe[" + id_type + "]");
            return;
        }
        validate_value(context, call.args.front(), id_type, tag + " argument");
        if (method == "get") {
            require_result_type("ref " + payload_type);
        } else if (method == "get_mut") {
            require_result_type("ref mut " + payload_type);
        } else if (method == "try_get") {
            require_result_type("Result[ref " + payload_type + ", ArenaError]");
        } else {
            require_result_type("Result[ref mut " + payload_type + ", ArenaError]");
        }
        return;
    }
    const bool is_sized_method = method == "len" ||
        method == "chars_count" || method == "is_empty";
    const bool is_search_method = method == "starts_with" || method == "ends_with" ||
        method == "contains";
    const bool is_known_receiver_method = tag == "Anchor.get" || tag == "String.as_str" ||
        tag == "String.clone" || tag == "Str.as_str" || tag == "Str.to_string" ||
        tag == "Str.as_c_str" || tag == "String.as_c_str" ||
        method == "as_bytes" || method == "as_mut_bytes" ||
        tag == "Array.span" || tag == "Vec.span" ||
        tag == "Array.try_span" || tag == "Vec.try_span" ||
        is_sized_method ||
        is_search_method || method == "capacity";
    if (!is_known_receiver_method) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' is not supported by the native backend yet (only Char.from, String.as_str, "
            "String.clone, Str.as_str, Str.to_string, Str.as_c_str, String.as_c_str, "
            "Str.as_bytes, String.as_bytes, Vec.as_bytes, Vec.as_mut_bytes, "
            "Span.as_bytes, Array.as_bytes, Array.as_mut_bytes, "
            "String.len, String.chars_count, String.is_empty, String.capacity, "
            "Vec.literal, Vec.len, Vec.is_empty, Vec.capacity, Vec.span, Vec.try_span, "
            "Vec.push, Vec.try_push, Vec.pop, Vec.clear, Vec.truncate, "
            "Vec.reserve, Vec.try_reserve, Vec.shrink_to_fit, "
            "Array.len, Array.is_empty, "
            "Set.literal, Set.insert, Set.contains, Set.remove, Set.len, "
            "Set.is_empty, Map.literal, Map.insert, Map.get, Map.get_mut, "
            "Map.contains, "
            "Map.remove, Map.len, Map.is_empty, Map.clear, Map.reserve, "
            "Map.try_reserve, Map.shrink_to_fit, Set.clear, Set.reserve, "
            "Set.try_reserve, Set.shrink_to_fit, Queue.push, Queue.try_push, "
            "Queue.pop, Queue.clear, Queue.truncate, Queue.reserve, "
            "Queue.try_reserve, Queue.shrink_to_fit, "
            "Queue.len, Queue.is_empty, Hash.hash, Equal.equal, "
            "Array.replace, Vec.replace, "
            "Arena.new, Arena.alloc, Arena.try_alloc, Arena.get, Arena.get_mut, "
            "Arena.try_get, Arena.try_get_mut, Arena.reset, Arena.len, "
            "Pool.new, Pool.alloc, Pool.try_alloc, Pool.get, Pool.get_mut, "
            "Pool.try_get, Pool.try_get_mut, Pool.reset, Pool.len, Pool.take, "
            "Anchor.new, Anchor.get, Str.len, Str.chars_count, Str.is_empty, Str.starts_with, "
            "Str.ends_with, Str.contains, Span.len, Span.is_empty, "
            "Array.span and Array.try_span).");
    }
    if (!call.builtinReceiver.has_value()) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' has no explicit receiver value.");
    }
    // span() takes no arguments, span(a, b) and try_span(a, b)
    // take the half-open range bounds.
    const bool is_span_range = method == "try_span" ||
        (method == "span" && call.args.size() == 2);
    const std::size_t expected_args = is_span_range ? 2
        : is_search_method ? 1 : 0;
    if (call.args.size() != expected_args) {
        reject_admission(context.where() + ": builtin '" + tag + "' takes " +
            std::to_string(expected_args) + (expected_args == 1 ? " argument, got " : " arguments, got ") +
            std::to_string(call.args.size()) + ".");
    }
    const LirValue& receiver = *call.builtinReceiver;
    const DirectTypeInfo receiver_type =
        require_admitted_type(context, receiver.type, "builtin receiver");
    const std::string receiver_stripped = strip_direct_ref(receiver_type.normalized);
    const std::string receiver_base = type_base_name(receiver_stripped);
    // A qualified tag must name the actual receiver family; a bare
    // method tag is resolved from the receiver type alone.
    const std::size_t dot = tag.rfind('.');
    if (dot != std::string::npos && tag.substr(0, dot) != receiver_base) {
        reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
            receiver.type + "' does not match the builtin receiver family.");
    }
    if (tag == "Anchor.get") {
        const auto anchor = resolve_direct_type(context.program, receiver_stripped);
        if (!anchor.has_value() || anchor->kind != DirectTypeKind::Anchor) {
            reject_admission(context.where() + ": builtin 'Anchor.get' receiver type '" +
                receiver.type + "' is not Anchor[T].");
        }
        validate_value(context, receiver, receiver.type, "Anchor.get receiver");
        require_result_type("ref " + anchor->element_type);
        return;
    }
    if (tag == "Array.span" || tag == "Array.try_span") {
        // Span construction from a borrowed fixed array (maturity
        // K6): the span points at the owner's elements with the
        // array's static length.
        const auto array = resolve_direct_type(context.program, receiver_stripped);
        if (!array.has_value() || array->kind != DirectTypeKind::Array) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not Array[T, N] over a natively resolved element.");
        }
        validate_value(context, receiver, receiver.type, tag + " receiver");
        for (const auto& arg : call.args) {
            validate_value(context, arg, "USize", tag + " bound");
        }
        require_result_type(method == "try_span"
            ? "Maybe[Span[" + array->element_type + "]]"
            : "Span[" + array->element_type + "]");
        return;
    }
    if (tag == "Vec.span" || tag == "Vec.try_span") {
        const auto vec = resolve_direct_type(context.program, receiver_stripped);
        if (!vec.has_value() || vec->kind != DirectTypeKind::Vec) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not a Vec over a natively resolved element.");
        }
        validate_value(context, receiver, receiver.type, tag + " receiver");
        for (const auto& arg : call.args) {
            validate_value(context, arg, "USize", tag + " bound");
        }
        require_result_type(method == "try_span"
            ? "Maybe[Span[" + vec->element_type + "]]"
            : "Span[" + vec->element_type + "]");
        return;
    }
    if (is_search_method) {
        if (receiver_base != "Str") {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not Str.");
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        validate_value(context, call.args.front(), "ref Str", "Str search argument");
        require_result_type("Bool");
        return;
    }
    if (is_sized_method) {
        // `chars_count` is text-only: the Unicode scalar
        // count of a Str/String. `len` on text is the UTF-8
        // byte count, on collections their element count.
        const bool text_receiver =
            receiver_base == "Str" || receiver_base == "String";
        if ((method == "chars_count" && !text_receiver) ||
            (!text_receiver && receiver_base != "Span" &&
             receiver_base != "Vec" && receiver_base != "Set" &&
             receiver_base != "Map" && receiver_base != "Queue" &&
             receiver_base != "Array")) {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not Str, String, Span, Vec, Set, Map, Queue or Array.");
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        require_result_type(method == "is_empty" ? "Bool" : "USize");
        return;
    }
    if (method == "capacity") {
        if (receiver_base != "String" && receiver_base != "Vec") {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not String or Vec.");
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        require_result_type("USize");
        return;
    }
    if (method == "as_bytes" || method == "as_mut_bytes") {
        // Confined byte-buffer producers: read-only from text
        // or byte storage, mutable only from owned Vec/Array
        // byte storage. Sema already proved the element type;
        // admission re-checks it as the second fence.
        const bool mutable_borrow = method == "as_mut_bytes";
        const bool text_receiver =
            receiver_base == "Str" || receiver_base == "String";
        const auto owner =
            resolve_direct_type(context.program, receiver_stripped);
        const bool byte_storage =
            owner.has_value() && owner->element_type == "UInt8" &&
            (owner->kind == DirectTypeKind::Vec ||
             owner->kind == DirectTypeKind::Array ||
             (owner->kind == DirectTypeKind::Span &&
              !mutable_borrow));
        if ((mutable_borrow && !byte_storage) ||
            (!mutable_borrow && !text_receiver && !byte_storage)) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' receiver type '" + receiver.type +
                "' cannot lend " +
                (mutable_borrow ? "mutable" : "read-only") +
                " bytes (only Vec[UInt8]/Array[UInt8, N]" +
                (mutable_borrow
                     ? ""
                     : ", Span[UInt8], Str and String") +
                ").");
        }
        validate_value(context, receiver, receiver.type, tag + " receiver");
        require_result_type(mutable_borrow ? "MutBytes" : "Bytes");
        return;
    }
    // Text conversion pair (ratified design decision, 2026-12-23): String.as_str
    // borrows the owner, Str.as_str is the identity borrow of an
    // existing view, Str.to_string copies the view into an owned
    // String, String.clone copies the owner. The receiver family
    // in the tag must match the actual receiver (checked above).
    if (receiver_base != "String" && receiver_base != "Str") {
        reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
            receiver.type + "' is not String or Str.");
    }
    validate_value(context, receiver, receiver.type, "builtin receiver");
    require_result_type(
        tag == "String.as_str" || tag == "Str.as_str"
            ? "ref Str"
            : tag == "Str.as_c_str" || tag == "String.as_c_str"
                  ? "Result[CStr, CStrError]"
                  : "String");
}

} // namespace admission_detail

} // namespace claw::codegen::direct
