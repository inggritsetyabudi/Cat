#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/builtin_methods.h"

#include "claw_frontend/ast/ast.h"

#include <functional>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

ResolvedType SemanticAnalyzer::resolveTypeNode(
    const TypeNode* node,
    const std::unordered_set<std::string>& localTypeParams) {
    if (node && node->name == "Self") {
        if (!selfTypeAllowed) {
            reportError(
                node->span,
                "`Self` is only available inside a contract or an "
                "implements block, where it names the implementing "
                "type. Hint: write the concrete type here, or move "
                "this signature into a contract method such as "
                "`fn clone(self: ref) -> Self`.", "CAT0112");
            return makeUnknownType("Self");
        }
        // `Self` is the implementing type parameter of a contract or
        // implements block; marking it generic lets substitution
        // replace it with the concrete target type.
        ResolvedType type = makePlainType("Self");
        type.isGeneric = true;
        if (!node->viewKind.empty()) {
            type = asViewType(type, node->viewKind);
        }
        return type;
    }
    if (node && !node->isRawForeign && !inForeignSignature &&
        (isRawBorrowTypeName(node->name) ||
         node->name == "OwnedCStr")) {
        // `CStr`/`Bytes`/`MutBytes` are not storable Cat types:
        // the only spellings are `raw CStr` / `raw Bytes` /
        // `raw MutBytes` as a `foreign c` parameter, and the
        // only values are the borrowed Ok payload of
        // `text.as_c_str()` and the `as_bytes()` /
        // `as_mut_bytes()` borrows, which sema confines to
        // foreign call arguments. `OwnedCStr` stays unratified.
        // Reject by name instead of letting any of them resolve
        // as an ordinary Cat type.
        reportError(
            node->span,
            node->name == "OwnedCStr"
                ? "`OwnedCStr` is not a Cat type yet: owning a C "
                  "string (nullability, who frees it) is staged "
                  "pending a design decision. Hint: keep Cat text "
                  "as `Str` / `String` and borrow it across the "
                  "`foreign c` boundary with `as_c_str()`."
                : "`" + node->name +
                      "` is not a Cat type you can write: the only "
                      "spelling is `raw " + node->name +
                      "` as a `foreign c` parameter, and a value "
                      "comes only from `text.as_c_str()` or "
                      "`bytes.as_bytes()` / `bytes.as_mut_bytes()`, "
                      "a borrow confined to that foreign call. "
                      "Hint: keep the owner as `Str` / `String` / "
                      "`Vec[UInt8]` / `Span[UInt8]` everywhere else.",
            "CAT0115");
    }
    if (node && node->isRawForeign && !inForeignSignature) {
        reportError(
            node->span,
            "`raw " + node->name +
                "` may only appear in a `foreign c` signature. "
                "Hint: declare the C function inside "
                "`foreign c { ... }` and call it from a safe "
                "wrapper inside `raw { }`; a borrowed raw value "
                "comes from `text.as_c_str()` or "
                "`bytes.as_bytes()` / `bytes.as_mut_bytes()` and "
                "cannot be annotated, stored or returned.",
            "CAT0115");
    }
    // Dating gate for type positions (compatibility decision
    // 2027-01-01): naming a `@since`/`@deprecated` shape or
    // choice anywhere in the written type tree — a binding
    // annotation, a parameter, a field, a generic argument —
    // is a use of that API. The declaration's own
    // fields/payloads naming itself are suppressed by name,
    // and a generated constructor's self-reference by depth.
    if (node && compatSuppressionDepth == 0) {
        const std::function<void(const TypeNode*)> checkTypeTree =
            [&](const TypeNode* current) {
                if (!current) {
                    return;
                }
                if (!current->name.empty() &&
                    current->name != compatSuppressedTypeName &&
                    !localTypeParams.contains(current->name)) {
                    if (const auto it =
                            localCompatTypes.find(current->name);
                        it != localCompatTypes.end()) {
                        checkCompatUse(current->span, current->name,
                                       it->second);
                    } else if (const auto it = analysisResult.shapesByName.find(
                            current->name);
                        it != analysisResult.shapesByName.end() &&
                        !it->second.isTransitiveOnly) {
                        checkCompatUse(current->span, current->name,
                                       it->second.compat);
                    } else if (const auto it =
                                   analysisResult.choicesByName.find(
                                       current->name);
                               it !=
                                   analysisResult.choicesByName.end() &&
                               !it->second.isTransitiveOnly) {
                        checkCompatUse(current->span, current->name,
                                       it->second.compat);
                    }
                }
                for (const auto& param : current->params) {
                    checkTypeTree(param.get());
                }
                if (current->fnReturnType) {
                    checkTypeTree(current->fnReturnType.get());
                }
            };
        checkTypeTree(node);
    }
    ResolvedType type = typeCatalog.resolveType(node, localTypeParams, &diagnostics, target);
    if (node && node->isRawForeign &&
        isRawBorrowTypeName(type.name)) {
        // The `raw` view kind is what diagnostics spell and what
        // the as_c_str Ok payload / as_bytes value carries, so a
        // foreign parameter and the produced borrow are the
        // same type.
        type.viewKind = "raw";
        type.category = TypeCategory::View;
    }
    if (node) {
        validateAnchorPayloadType(type, node, "type positions");
        validateArenaTypesInType(type, node);
        validateArrayLayoutSizesInType(type, node->span);
        // Unit is a full value (PRD section 22 point 12): it may be
        // stored in bindings, parameters, fields, payloads, tuples
        // and generic arguments, and borrowed like any plain value.
        // Native lowering of stored Unit values is staged by name at
        // direct admission instead of being rejected here.
    }
    return type;
}

std::unordered_map<std::string, ResolvedType> SemanticAnalyzer::buildTypeBindingsChecked(
    const std::vector<std::string>& paramNames,
    const std::vector<ResolvedType>& argTypes,
    const std::string& context) {
    if (paramNames.empty()) {
        return {};
    }

    if (paramNames.size() != argTypes.size()) {
        reportError(
            "Generic argument count mismatch for " + context + ": expected " +
            std::to_string(paramNames.size()) + ", got " + std::to_string(argTypes.size()), "CAT0104");
    }

    return buildTypeBindings(paramNames, argTypes);
}

ResolvedType SemanticAnalyzer::instantiateGenericType(
    const ResolvedType& type,
    const std::vector<std::string>& paramNames,
    const std::vector<ResolvedType>& argTypes,
    const std::string& context) {
    const auto bindings = buildTypeBindingsChecked(paramNames, argTypes, context);
    return substituteType(type, bindings);
}

std::optional<MethodSignature> SemanticAnalyzer::lookupMethodSignature(
    const ResolvedType& receiverType,
    const std::string& methodName,
    std::optional<size_t> argCount) const {
    if (receiverType.isUnknown() || receiverType.isOpaqueExternal()) {
        return std::nullopt;
    }

    // Explicit arithmetic (PRD section 22 point 13): the ordinary
    // operators panic on overflow in every mode, so the other
    // behaviours are chosen by name. checked_* returns Maybe[T]
    // (None on overflow and on a zero divisor), wrapping_* wraps
    // modulo 2^width, saturating_* clamps at the bounds. Division
    // and remainder by zero still panic for wrapping_*/saturating_*;
    // only checked_* turns it into None. The receiver is copied
    // (plain scalar), the argument shares its exact integer type,
    // and integer literals adapt to it. Char is a Unicode scalar,
    // not an integer, and floats follow IEEE 754, so neither has
    // this family; those receivers are rejected by name below.
    {
        static const std::unordered_set<std::string> arithmeticMethods = {
            "checked_add", "checked_sub", "checked_mul", "checked_div",
            "checked_rem", "checked_neg",
            "wrapping_add", "wrapping_sub", "wrapping_mul", "wrapping_div",
            "wrapping_rem", "wrapping_neg",
            "saturating_add", "saturating_sub", "saturating_mul",
            "saturating_div", "saturating_rem", "saturating_neg"};
        if (arithmeticMethods.contains(methodName)) {
            const bool integerReceiver =
                (isIntegerLikeTypeName(receiverType.name) &&
                 receiverType.name != "Char" && receiverType.params.empty()) ||
                isIntegerLiteralType(receiverType);
            if (integerReceiver) {
                const ResolvedType valueType = isIntegerLiteralType(receiverType)
                    ? makePlainType("Int32")
                    : makePlainType(receiverType.name);
                MethodSignature signature;
                signature.name = methodName;
                // Preserve the receiver spelling (plain or ref) so a
                // borrowed scalar copies out through the same path
                // as an owned one; the value itself is never mutated.
                signature.receiverType = receiverType;
                if (isIntegerLiteralType(receiverType)) {
                    signature.receiverType = valueType;
                }
                if (!methodName.ends_with("_neg")) {
                    signature.function.paramTypes.push_back(valueType);
                }
                if (methodName.starts_with("checked_")) {
                    ResolvedType maybeType = makeOwnedType("Maybe");
                    maybeType.params.push_back(valueType);
                    signature.function.returnType = std::move(maybeType);
                } else {
                    signature.function.returnType = valueType;
                }
                signature.function.isExternal = true;
                signature.isBuiltin = true;
                return signature;
            }
            static const std::unordered_set<std::string> nonIntegerReceivers = {
                "Bool", "Char", "Float32", "Float64", "Float128",
                "Str", "String", "Unit"};
            if (nonIntegerReceivers.contains(receiverType.name)) {
                MethodSignature signature;
                signature.name = methodName;
                signature.receiverType = receiverType;
                if (!methodName.ends_with("_neg")) {
                    signature.function.paramTypes.push_back(makeUnknownType());
                }
                signature.function.returnType = makeUnknownType();
                signature.function.isExternal = true;
                signature.isBuiltin = true;
                signature.isUnratifiedBuiltin = true;
                return signature;
            }
        }
    }

    if (receiverType.name == "Arena" || receiverType.name == "Pool") {
        // Arena final surface, shared identically by Arena[T] (heap,
        // growing) and Pool[T, N] (inline, fixed capacity; a full
        // pool is OOM: alloc aborts, try_alloc returns None). The
        // receiver borrow kind is the contract:
        // alloc/try_alloc/get_mut/try_get_mut/reset mutate the
        // receiver (ref mut), get/try_get/len only read it (ref).
        // get/get_mut/try_get/try_get_mut return a borrow rooted in
        // the receiver, so the existing borrow checker blocks
        // alloc/reset/get_mut while that borrow is live. There is no
        // per-slot free on either type.
        const ResolvedType payload = !receiverType.params.empty()
            ? receiverType.params.front()
            : makeUnknownType();
        ResolvedType idType = makePlainType("Id");
        idType.params.push_back(payload);
        MethodSignature signature;
        signature.name = methodName;
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        if (methodName == "alloc" || methodName == "try_alloc") {
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(payload);
            if (methodName == "alloc") {
                signature.function.returnType = idType;
            } else {
                ResolvedType maybeType = makeOwnedType("Maybe");
                maybeType.params.push_back(idType);
                signature.function.returnType = std::move(maybeType);
            }
            return signature;
        }
        if (methodName == "get" || methodName == "get_mut" ||
            methodName == "try_get" || methodName == "try_get_mut") {
            const bool mutableBorrow = methodName == "get_mut" || methodName == "try_get_mut";
            signature.receiverType = asViewType(receiverType, mutableBorrow ? "ref mut" : "ref");
            signature.function.paramTypes.push_back(idType);
            signature.viewReturnFromReceiver = true;
            ResolvedType borrowType = asViewType(payload, mutableBorrow ? "ref mut" : "ref");
            if (methodName == "get" || methodName == "get_mut") {
                signature.function.returnType = std::move(borrowType);
            } else {
                ResolvedType resultType = makeOwnedType("Result");
                resultType.params.push_back(std::move(borrowType));
                resultType.params.push_back(makePlainType("ArenaError"));
                signature.function.returnType = std::move(resultType);
            }
            return signature;
        }
        if (methodName == "reset") {
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.returnType = makePlainType("Unit");
            return signature;
        }
        if (methodName == "len") {
            signature.receiverType = asViewType(receiverType, "ref");
            signature.function.returnType = makePlainType("USize");
            return signature;
        }
        if (receiverType.name == "Pool" && methodName == "take") {
            // Static take (ratified design decision, 2026-12-21): the
            // general rule for a static whose type has mutating
            // methods. A static is shared by default, so nobody
            // could call alloc; take() claims the one exclusive
            // handle (ref mut) for the whole program, a second
            // take() panics, and afterwards the pool is ordinary
            // with no per-call overhead. Sema restricts the
            // receiver to a static declaration; a local pool is
            // already exclusively owned and has no take().
            signature.receiverType = asViewType(receiverType, "ref");
            signature.function.returnType = asViewType(receiverType, "ref mut");
            signature.viewReturnFromReceiver = true;
            return signature;
        }
        return std::nullopt;
    }

    if (receiverType.name == "Anchor" && methodName == "get" && receiverType.params.size() == 1) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "ref");
        signature.function.returnType = asViewType(receiverType.params.front(), "ref");
        signature.function.isExternal = true;
        signature.viewReturnFromReceiver = true;
        signature.isBuiltin = true;
        return signature;
    }

    // Set/Map/Queue minimal surface (ratified design decision, 2026-12-24).
    // Insertion order is the iteration order; the hash only
    // decides lookup. Mutating methods take `ref mut`, reading
    // methods `ref`, so a live scan item or `Map.get` borrow
    // blocks mutation through the ordinary borrow rules, and
    // `Map.get_mut`'s exclusive borrow blocks every other
    // access to the owner while it is live. Key
    // types must implement `Hash` + `Equal`; that gate needs a
    // diagnostic, so it runs at the call site
    // (validateCollectionKeyType), not in this const lookup.
    // len/is_empty come from the builtin method table.
    if ((receiverType.name == "Set" && receiverType.params.size() == 1) ||
        (receiverType.name == "Map" && receiverType.params.size() == 2) ||
        (receiverType.name == "Queue" && receiverType.params.size() == 1)) {
        const ResolvedType keyType = receiverType.params.front();
        const ResolvedType valueType = receiverType.name == "Map"
            ? receiverType.params[1]
            : receiverType.params.front();
        const auto maybeOf = [](const ResolvedType& payload) {
            ResolvedType maybeType = makeOwnedType("Maybe");
            maybeType.params.push_back(payload);
            return maybeType;
        };
        MethodSignature signature;
        signature.name = methodName;
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        if (receiverType.name == "Set" && methodName == "insert") {
            // True when the value is new; on a duplicate the
            // incoming value is dropped once and the stored
            // element (and its position) is kept.
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(keyType);
            signature.function.returnType = makePlainType("Bool");
            return signature;
        }
        if (receiverType.name == "Map" && methodName == "insert") {
            // Returns the replaced value (`None` when the key is
            // new) and is must-use like every Maybe. On a
            // duplicate key the value is replaced, the stored
            // key and its position are kept, and the incoming
            // key is dropped once.
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(keyType);
            signature.function.paramTypes.push_back(valueType);
            signature.function.returnType = maybeOf(valueType);
            return signature;
        }
        if ((receiverType.name == "Set" || receiverType.name == "Map") &&
            methodName == "contains") {
            signature.receiverType = asViewType(receiverType, "ref");
            signature.function.paramTypes.push_back(asViewType(keyType, "ref"));
            signature.function.returnType = makePlainType("Bool");
            return signature;
        }
        if (receiverType.name == "Set" && methodName == "remove") {
            // True when an element was removed (and dropped);
            // the remaining elements keep their relative order.
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(asViewType(keyType, "ref"));
            signature.function.returnType = makePlainType("Bool");
            return signature;
        }
        if (receiverType.name == "Map" && methodName == "remove") {
            // The removed value, or `None`; the stored key is
            // dropped and the remaining entries keep their order.
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(asViewType(keyType, "ref"));
            signature.function.returnType = maybeOf(valueType);
            return signature;
        }
        if (receiverType.name == "Map" &&
            (methodName == "get" || methodName == "get_mut")) {
            // A borrow of the stored value, bound to the map:
            // while it is live the map cannot be mutated, moved
            // or dropped (ordinary borrow rules). `get_mut`
            // (ratified design decision, 2026-12-26) is the exact mirror with a
            // `ref mut` receiver and a `ref mut V` payload: the
            // key argument stays a read-only `ref K` (the stored
            // key and its hash are never reachable through the
            // value borrow), and the exclusive receiver borrow
            // is what rejects a second `get_mut`, a live `get`,
            // and insert/remove/move/reassign of the owner while
            // the result is live. `Set` has no `get_mut`: its
            // element is the key, so mutating it in place would
            // corrupt the stored hash.
            const bool mutableBorrow = methodName == "get_mut";
            signature.receiverType =
                asViewType(receiverType, mutableBorrow ? "ref mut" : "ref");
            signature.function.paramTypes.push_back(asViewType(keyType, "ref"));
            signature.function.returnType = maybeOf(
                asViewType(valueType, mutableBorrow ? "ref mut" : "ref"));
            signature.viewReturnFromReceiver = true;
            return signature;
        }
        if (receiverType.name == "Queue" && methodName == "push") {
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(valueType);
            signature.function.returnType = makePlainType("Unit");
            return signature;
        }
        if (receiverType.name == "Queue" && methodName == "try_push") {
            // Cermin Vec.try_push: None when stored, Some(value)
            // back when allocation fails; must-use Maybe.
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.paramTypes.push_back(valueType);
            signature.function.returnType = maybeOf(valueType);
            return signature;
        }
        if (receiverType.name == "Queue" && methodName == "pop") {
            // First in, first out; `None` when empty. The element
            // moves out to the caller.
            signature.receiverType = asViewType(receiverType, "ref mut");
            signature.function.returnType = maybeOf(valueType);
            return signature;
        }
        // len/is_empty and the staged capacity family fall
        // through to the builtin method table below.
    }

    // Confined byte-buffer producers: `as_bytes()` lends the
    // owner's bytes read-only as `raw Bytes`, `as_mut_bytes()`
    // lends owned mutable byte storage as `raw MutBytes`.
    // Only `UInt8` elements have a proven byte layout; a Span
    // is already a read-only borrow, so it has no mutable
    // form (lend from the owner instead). The result is a
    // borrow bound to the receiver (viewReturnFromReceiver):
    // while it is live the owner cannot mutate, move or drop,
    // and the exclusive `ref mut` receiver of `as_mut_bytes`
    // rejects a second mutable borrow or any read of the
    // owner. Sema confines the value to a matching foreign
    // argument inside `raw { }`.
    if ((methodName == "as_bytes" || methodName == "as_mut_bytes") &&
        !receiverType.params.empty() &&
        receiverType.params.front().name == "UInt8" &&
        receiverType.params.front().viewKind.empty() &&
        receiverType.params.front().params.empty() &&
        ((receiverType.name == "Vec" &&
          receiverType.params.size() == 1) ||
         (receiverType.name == "Array" &&
          receiverType.params.size() == 2) ||
         (receiverType.name == "Span" &&
          receiverType.params.size() == 1 &&
          methodName == "as_bytes"))) {
        const bool mutableBorrow = methodName == "as_mut_bytes";
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType =
            asViewType(receiverType, mutableBorrow ? "ref mut" : "ref");
        ResolvedType borrowType;
        borrowType.name = mutableBorrow ? "MutBytes" : "Bytes";
        borrowType.viewKind = "raw";
        borrowType.category = TypeCategory::View;
        signature.function.returnType = std::move(borrowType);
        signature.function.isExternal = true;
        signature.viewReturnFromReceiver = true;
        signature.isBuiltin = true;
        return signature;
    }

    // Span[T] construction (ratified design decision, 2026-12-19, PRD section 22
    // point 4): span() is the whole owner, x.span(a, b) borrows
    // elements [a, b) and traps out of range in every mode, and
    // x.try_span(a, b) returns Maybe[Span[T]] and never traps.
    // The receiver borrow kind carries into the span: from a
    // shared borrow the span is read-only, from ref mut it is
    // the unique mutable view, and while it is live the source
    // cannot change size (ordinary borrow rules; the
    // specification is dataflow, the lexical checker is
    // scaffolding that rejects a superset). Arity selects the
    // form; a wrong arity keeps the span() signature so the
    // call-site arity diagnostic fires. Span.span sub-spans
    // are not part of the design and stay unknown methods, and
    // indexing a collection with a range is not a Span form.
    // Array[T, N] carries two type arguments (element + length);
    // the old params.size()==1 condition could never match an
    // Array, so Array.span() was rejected as an unknown method
    // (maturity K2/K6).
    if ((methodName == "span" || methodName == "try_span") &&
        ((receiverType.name == "Vec" && receiverType.params.size() == 1) ||
         (receiverType.name == "Array" && receiverType.params.size() == 2))) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "ref");
        if (methodName == "try_span" || (argCount.has_value() && *argCount == 2)) {
            signature.function.paramTypes.push_back(makePlainType("USize"));
            signature.function.paramTypes.push_back(makePlainType("USize"));
        }
        ResolvedType spanType = makeOwnedType("Span");
        spanType.params.push_back(receiverType.params.front());
        if (methodName == "try_span") {
            ResolvedType maybeType = makeOwnedType("Maybe");
            maybeType.params.push_back(std::move(spanType));
            signature.function.returnType = std::move(maybeType);
        } else {
            signature.function.returnType = std::move(spanType);
        }
        signature.function.isExternal = true;
        signature.viewReturnFromReceiver = true;
        signature.isBuiltin = true;
        return signature;
    }

    // replace (PRD section 22 point 5): indexing borrows an
    // element, it never moves it out; replace(index, value) on a
    // ref mut receiver swaps the element and returns the old one
    // by value, bounds-checked in every mode. The exclusive
    // receiver borrow is what keeps a live Span from observing
    // the swap.
    if (methodName == "replace" &&
        ((receiverType.name == "Vec" && receiverType.params.size() == 1) ||
         (receiverType.name == "Array" && receiverType.params.size() == 2))) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "ref mut");
        signature.function.paramTypes.push_back(makePlainType("USize"));
        signature.function.paramTypes.push_back(receiverType.params.front());
        signature.function.returnType = receiverType.params.front();
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        return signature;
    }

    // Vec growth (ratified 2026-12-19, PRD section 2):
    // push/try_push/pop on a ref mut receiver over the plain scalar
    // or Id[T] element slice. push aborts on allocation failure like
    // Arena.alloc; try_push returns Maybe[T] (None stored, Some(value)
    // hands the element back); pop returns Maybe[T], None when empty,
    // and moves the element out. The exclusive receiver borrow is
    // what keeps a live Span from observing a reallocation.
    // truncate stays staged: register it with an element-shaped
    // signature only so `check` rejects it by name with a tutor hint
    // (like clear/reserve/shrink_to_fit); no backend lowers it.
    if (receiverType.name == "Vec" && receiverType.params.size() == 1 &&
        (methodName == "push" || methodName == "try_push" ||
         methodName == "pop" || methodName == "truncate")) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "ref mut");
        if (methodName == "push" || methodName == "try_push") {
            signature.function.paramTypes.push_back(receiverType.params.front());
        }
        if (methodName == "push") {
            signature.function.returnType = makePlainType("Unit");
        } else if (methodName == "try_push" || methodName == "pop") {
            ResolvedType maybeType = makeOwnedType("Maybe");
            maybeType.params.push_back(receiverType.params.front());
            signature.function.returnType = std::move(maybeType);
        } else {
            signature.function.paramTypes.push_back(makePlainType("USize"));
            signature.function.returnType = makePlainType("Unit");
            signature.isUnratifiedBuiltin = true;
        }
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        return signature;
    }

    for (const auto& spec : builtin_methods::builtinMethodSpecs()) {
        if (spec.receiverName != receiverType.name || spec.methodName != methodName) {
            continue;
        }

        MethodSignature signature;
        signature.name = spec.methodName;
        signature.receiverType = asViewType(receiverType, spec.receiverViewKind);
        signature.function.paramTypes = spec.paramTypes;
        signature.function.returnType = spec.returnType;
        signature.function.isExternal = true;
        signature.viewReturnSourceArg = spec.viewReturnSourceArg;
        signature.viewReturnFromReceiver = spec.viewReturnFromReceiver;
        signature.isBuiltin = true;
        signature.isUnratifiedBuiltin = spec.unratified;
        return signature;
    }

    const std::string fullMethodName = receiverType.name + "." + methodName;
    auto it = analysisResult.functionsByName.find(fullMethodName);
    if (it == analysisResult.functionsByName.end() &&
        !receiverType.nominalIdentity.empty()) {
        // The receiver's spelling may be the defining module's
        // name while the method registered under this module's
        // import alias (or the reverse). Nominal identity is the
        // type itself, so it decides the lookup, not spelling.
        const std::string suffix = "." + methodName;
        for (auto candidate = analysisResult.functionsByName.begin();
             candidate != analysisResult.functionsByName.end(); ++candidate) {
            const std::string& key = candidate->first;
            if (key.size() <= suffix.size() ||
                key.compare(key.size() - suffix.size(), suffix.size(),
                            suffix) != 0 ||
                !candidate->second.receiverType.has_value() ||
                candidate->second.receiverType->nominalIdentity !=
                    receiverType.nominalIdentity) {
                continue;
            }
            if (it != analysisResult.functionsByName.end() &&
                it->second.identity != candidate->second.identity) {
                it = analysisResult.functionsByName.end();
                break;
            }
            it = candidate;
        }
    }
    if (it != analysisResult.functionsByName.end()) {
        if (!it->second.receiverType.has_value()) {
            return std::nullopt;
        }
        // A method belongs to one nominal declaration: a same-spelled
        // shape from another module must not inherit this module's
        // methods (its layout may differ field by field).
        const ResolvedType& declaredReceiver = *it->second.receiverType;
        if (!receiverType.nominalIdentity.empty() &&
            !declaredReceiver.nominalIdentity.empty() &&
            receiverType.nominalIdentity != declaredReceiver.nominalIdentity) {
            return std::nullopt;
        }
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = it->second.receiverType.value();
        signature.function = it->second;
        signature.isBuiltin = false;
        signature.contractName = it->second.contractName;
        signature.contractIdentity = it->second.contractIdentity;
        if (it->second.isGeneric()) {
            // A generic implements block (`implements Box[T] with
            // Show with T: Show`) monomorphizes at the receiver:
            // bind its type parameters from the receiver's type
            // arguments, substitute through the signature, and hand
            // the bounds to the call site to prove.
            std::unordered_map<std::string, ResolvedType> bindings;
            const auto& declaredParams = declaredReceiver.params;
            for (size_t i = 0; i < declaredParams.size() &&
                                i < receiverType.params.size();
                 ++i) {
                if (declaredParams[i].isGeneric) {
                    bindings[declaredParams[i].name] = receiverType.params[i];
                }
            }
            // A parameter that only appears nested in the target
            // (`implements Box[Vec[T]] ...`) binds from the matching
            // nested argument position.
            const std::function<void(const ResolvedType&, const ResolvedType&)>
                bindNested = [&](const ResolvedType& pattern,
                                 const ResolvedType& actual) {
                    if (pattern.isGeneric) {
                        bindings.emplace(pattern.name, actual);
                        return;
                    }
                    for (size_t i = 0; i < pattern.params.size() &&
                                        i < actual.params.size();
                         ++i) {
                        bindNested(pattern.params[i], actual.params[i]);
                    }
                };
            bindNested(declaredReceiver, receiverType);
            signature.function.returnType =
                substituteType(signature.function.returnType, bindings);
            for (auto& paramType : signature.function.paramTypes) {
                paramType = substituteType(paramType, bindings);
            }
            const std::string viewKind = declaredReceiver.viewKind;
            ResolvedType substitutedReceiver =
                substituteType(declaredReceiver, bindings);
            signature.receiverType = viewKind.empty()
                ? substitutedReceiver
                : asViewType(substitutedReceiver, viewKind);
            signature.function.receiverType = signature.receiverType;
            signature.isGenericImpl = true;
            for (const auto& bound : it->second.bounds) {
                const auto actualIt = bindings.find(bound.param);
                if (actualIt == bindings.end()) {
                    continue;
                }
                BoundCheck check;
                check.param = bound.param;
                check.contract = bound.contract;
                check.contractIdentity = bound.contractIdentity;
                for (const auto& arg : bound.contractArgs) {
                    check.contractArgs.push_back(substituteType(arg, bindings));
                }
                check.actual = actualIt->second;
                signature.boundChecks.push_back(std::move(check));
            }
        }
        return signature;
    }

    // Contract methods without a hand-written body in this module:
    // a bound method on a generic parameter, and builtin/derived
    // `Show` (`value.show()`).
    return contractMethodSignature(receiverType, methodName);
}

} // namespace claw::frontend
