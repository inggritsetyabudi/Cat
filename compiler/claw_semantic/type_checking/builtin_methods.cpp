#include "claw_semantic/type_checking/builtin_methods.h"

#include <algorithm>
#include <initializer_list>
#include <set>

namespace claw::frontend::builtin_methods {
namespace {

ResolvedType makePlainType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Plain;
    return type;
}

ResolvedType makeOwnedType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Owned;
    return type;
}

ResolvedType makeStrViewType() {
    ResolvedType type;
    type.name = "Str";
    type.viewKind = "ref";
    type.category = TypeCategory::View;
    return type;
}

// `Result[raw CStr, CStrError]`: the Ok payload is a borrowed
// C string pointer into the receiver text (view kind `raw`, so
// diagnostics spell it `raw CStr` while the IR spelling stays
// `CStr`); the Fail payload is the builtin CStrError choice.
ResolvedType makeRawBorrowType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.viewKind = "raw";
    type.category = TypeCategory::View;
    return type;
}

ResolvedType makeCStrResultType() {
    ResolvedType payload;
    payload.name = "CStr";
    payload.viewKind = "raw";
    payload.category = TypeCategory::View;
    ResolvedType result;
    result.name = "Result";
    result.category = TypeCategory::Owned;
    result.params.push_back(payload);
    result.params.push_back(makePlainType("CStrError"));
    return result;
}

ResolvedType asViewType(const ResolvedType& base, const std::string& viewKind) {
    ResolvedType adapted = base;
    adapted.viewKind = viewKind;
    adapted.viewScope = base.viewScope;
    adapted.category = viewKind.empty() ? base.category : TypeCategory::View;
    return adapted;
}

} // namespace

const std::vector<BuiltinMethodSpec>& builtinMethodSpecs() {
    static const std::vector<BuiltinMethodSpec> specs = [] {
        std::vector<BuiltinMethodSpec> entries;
        // `staged` marks a registered method with no lowering in any
        // backend: sema rejects it by name instead of letting check
        // pass and a backend fail later (collections audit, jalur D).
        auto addSizedRefMethods = [&](const std::string& receiverName, bool staged = false) {
            entries.push_back(BuiltinMethodSpec{receiverName, "len", "ref", {}, makePlainType("USize"), std::nullopt, false, staged});
            entries.push_back(BuiltinMethodSpec{receiverName, "is_empty", "ref", {}, makePlainType("Bool"), std::nullopt, false, staged});
        };
        auto addTextSearchMethods = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "starts_with", "ref", {asViewType(makeOwnedType(receiverName), "ref")}, makePlainType("Bool")});
            entries.push_back(BuiltinMethodSpec{receiverName, "ends_with", "ref", {asViewType(makeOwnedType(receiverName), "ref")}, makePlainType("Bool")});
        };
        // capacity() is a representation fact on String/Vec only.
        // has_capacity and Map/Set/Queue capacity were removed
        // from the planned surface at 0.4 ratification (ambiguous
        // name; hash-table capacity is internal), so they are not
        // registered even as staged: nearMissMethodHint tutors the
        // spelling that exists instead.
        auto addCapacityRefMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "capacity", "ref", {}, makePlainType("USize"), std::nullopt, false, false});
        };
        // Capacity family (D5 ratified 2027-01-01,
        // spec/abstraction-surface.md): clear/reserve/
        // try_reserve/shrink_to_fit on Vec/Map/Set/Queue, plus
        // truncate on the ordered Vec/Queue only (a Map/Set
        // has no tail to truncate; nearMissMethodHint tutors
        // clear/remove there). clear keeps capacity and drops
        // each live element exactly once; reserve(additional)
        // is additive and aborts on allocation failure like
        // push/insert; try_reserve is the failure channel
        // mirroring try_push, returning must-use Maybe[Unit]
        // (Some(()) reserved, None failed with the container
        // unchanged); shrink_to_fit may reallocate and
        // promises no exact capacity; truncate keeps the front
        // n elements, drops the tail exactly once, and is a
        // no-op at or past len. Builtin methods carry no
        // @since stamp mechanism (chars_count has none either);
        // the 0.4 dating lives in the spec and changelog.
        auto addClearRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "clear", "ref mut", {}, makePlainType("Unit")});
        };
        auto addReserveRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "reserve", "ref mut", {makePlainType("USize")}, makePlainType("Unit")});
            ResolvedType maybeUnit = makeOwnedType("Maybe");
            maybeUnit.params.push_back(makePlainType("Unit"));
            entries.push_back(BuiltinMethodSpec{receiverName, "try_reserve", "ref mut", {makePlainType("USize")}, maybeUnit});
        };
        auto addShrinkToFitRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "shrink_to_fit", "ref mut", {}, makePlainType("Unit")});
        };
        auto addTruncateRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "truncate", "ref mut", {makePlainType("USize")}, makePlainType("Unit")});
        };
        // Explicit integer arithmetic (PRD section 22 point 13):
        // checked_* returns Maybe[T] (None on overflow or division by
        // zero), wrapping_* wraps, saturating_* clamps. The receiver
        // is a plain copy value, not a borrow, so receiverViewKind is
        // empty: "ref" would demand an owned/view receiver in
        // canBorrowAsView and reject every plain scalar. Only the
        // integer types register these; Float/Char/Bool receivers
        // keep the unknown-method diagnostic.
        auto addIntegerArithmeticMethods = [&](const std::string& receiverName) {
            const ResolvedType selfType = makePlainType(receiverName);
            ResolvedType maybeSelfType = makeOwnedType("Maybe");
            maybeSelfType.params.push_back(selfType);
            for (const std::string family : {"checked", "wrapping", "saturating"}) {
                const ResolvedType returnType =
                    family == "checked" ? maybeSelfType : selfType;
                for (const std::string op : {"add", "sub", "mul", "div", "rem"}) {
                    entries.push_back(BuiltinMethodSpec{
                        receiverName, family + "_" + op, "", {selfType}, returnType});
                }
                entries.push_back(BuiltinMethodSpec{
                    receiverName, family + "_neg", "", {}, returnType});
            }
        };
        // Text length has exactly two explicit questions
        // (author correction 2027-01-01): `len()` is the
        // UTF-8 byte count, read from the header in O(1) --
        // bytes stay the internal storage of the Str/String
        // abstraction, as in Rust's `String::len` -- and
        // `chars_count()` is the number of Unicode scalar
        // values (not grapheme clusters), counted in lowering
        // as the non-continuation UTF-8 bytes (valid UTF-8 is
        // guaranteed by construction). There is no stdlib
        // `char_count(text)` twin: the method is the one way.
        addSizedRefMethods("Str");
        addSizedRefMethods("String");
        for (const std::string receiverName : {"Str", "String"}) {
            entries.push_back(BuiltinMethodSpec{
                receiverName, "chars_count", "ref", {},
                makePlainType("USize")});
        }
        addSizedRefMethods("Span");
        // Vec.len/is_empty/capacity lower natively for the plain
        // scalar or Id[T] element slice; Array.len/is_empty are
        // the compile-time N from Array[T, N] (never empty: N >= 1).
        // Set/Map/Queue len/is_empty are part of the minimal
        // frontend surface (ratified design decision, 2026-12-24); their storage
        // lowering is staged at backend admission, not in check.
        // The element-shaped methods (insert/contains/remove/
        // get/push/pop) live in lookupMethodSignature.
        addSizedRefMethods("Vec");
        addSizedRefMethods("Array");
        addSizedRefMethods("Map");
        addSizedRefMethods("Set");
        addSizedRefMethods("Queue");

        // `as_c_str` (ratified design decision, 2026-12-26): a borrowed `raw CStr`
        // for `foreign c` / `raw` use only. The result is
        // must-use `Result[raw CStr, CStrError]`: Ok borrows the
        // receiver bytes with no allocation and no copy (the
        // terminator is part of the text representation), Fail
        // is InteriorNul or NotTerminated, never a truncation or
        // a silent panic. The borrow is bound to the receiver
        // (viewReturnFromReceiver), so the owner cannot mutate,
        // move or drop while the result is live, and sema
        // confines the payload to foreign call arguments.
        for (const std::string receiverName : {"Str", "String"}) {
            entries.push_back(BuiltinMethodSpec{
                receiverName, "as_c_str", "ref", {},
                makeCStrResultType(), std::nullopt, true, false});
        }

        // `as_bytes` on text: the read-only confined
        // `raw Bytes` borrow of the UTF-8 bytes (interior NUL
        // included; the explicit length replaces the CStr
        // terminator scan). There is no `as_mut_bytes` on text:
        // foreign code writing through it could break the
        // UTF-8 invariant every `Str`/`String` relies on.
        // The Vec/Span/Array producers are element-shaped and
        // live in lookupMethodSignature.
        for (const std::string receiverName : {"Str", "String"}) {
            entries.push_back(BuiltinMethodSpec{
                receiverName, "as_bytes", "ref", {},
                makeRawBorrowType("Bytes"), std::nullopt, true,
                false});
        }

        addTextSearchMethods("Str");

        addCapacityRefMethod("String");
        entries.push_back(BuiltinMethodSpec{"String", "as_str", "ref", {}, makeStrViewType(), std::nullopt, true});
        entries.push_back(BuiltinMethodSpec{"String", "clone", "ref", {}, makeOwnedType("String")});
        // Str/String conversion pair (ratified design decision, 2026-12-23): as_str
        // borrows without allocating, to_string copies into an
        // owned String (allocates). On a Str receiver as_str is
        // the identity borrow: the result is bound to the same
        // source as the receiver view, so mutating/moving the
        // owner behind it is rejected exactly as for
        // String.as_str (viewReturnFromReceiver). String has no
        // to_string of its own: clone() is already the owned
        // copy, and as_str().to_string() spells the borrow-then-
        // copy path (nearMissMethodHint names both).
        entries.push_back(BuiltinMethodSpec{"Str", "as_str", "ref", {}, makeStrViewType(), std::nullopt, true});
        entries.push_back(BuiltinMethodSpec{"Str", "to_string", "ref", {}, makeOwnedType("String")});

        entries.push_back(BuiltinMethodSpec{"Str", "contains", "ref", {asViewType(makeOwnedType("Str"), "ref")}, makePlainType("Bool")});

        ResolvedType byteRange = makePlainType("Range");
        byteRange.params.push_back(makePlainType("USize"));
        ResolvedType safeStrRange = makePlainType("Maybe");
        safeStrRange.params.push_back(asViewType(makeOwnedType("Str"), "ref"));
        entries.push_back(BuiltinMethodSpec{
            "Str", "get", "ref", {byteRange}, safeStrRange, std::nullopt, true});

        for (const std::string integerType :
             {"Int8", "Int16", "Int32", "Int64", "Int128",
              "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize"}) {
            addIntegerArithmeticMethods(integerType);
        }

        addCapacityRefMethod("Vec");

        addClearRefMutMethod("Vec");
        addClearRefMutMethod("Map");
        addClearRefMutMethod("Set");
        addClearRefMutMethod("Queue");

        addReserveRefMutMethod("Vec");
        addReserveRefMutMethod("Map");
        addReserveRefMutMethod("Set");
        addReserveRefMutMethod("Queue");

        addShrinkToFitRefMutMethod("Vec");
        addShrinkToFitRefMutMethod("Map");
        addShrinkToFitRefMutMethod("Set");
        addShrinkToFitRefMutMethod("Queue");

        addTruncateRefMutMethod("Vec");
        addTruncateRefMutMethod("Queue");
        return entries;
    }();
    return specs;
}

std::string unratifiedBuiltinMethodMessage(
    const std::string& receiverName,
    const std::string& methodName) {
    const std::string call = "`" + receiverName + "." + methodName + "(...)`";
    std::string hint;
    if (methodName.starts_with("checked_") || methodName.starts_with("wrapping_") ||
        methodName.starts_with("saturating_")) {
        return call + " is only available on integer types: `" + receiverName +
            "` has no overflow behaviour to choose. Hint: Char is a Unicode "
            "scalar value (convert with `value as UInt32` first if you need "
            "arithmetic), floats follow IEEE 754 and never panic on overflow, "
            "and Bool/Unit/text have no arithmetic; the ordinary operators "
            "panic on integer overflow in every mode.";
    }
    if (receiverName == "Vec") {
        hint = "Hint: use vec[...] with len(), is_empty(), capacity(), span(), "
               "span(a, b), try_span(a, b), push(), try_push(), pop(), replace(), "
               "clear(), truncate(n), reserve(additional), "
               "try_reserve(additional), shrink_to_fit(), indexing and scan.";
    } else if (receiverName == "Set") {
        hint = "Hint: a Set has insert(value), contains(ref value), "
               "remove(ref value), clear(), reserve(additional), "
               "try_reserve(additional), shrink_to_fit(), len(), "
               "is_empty() and scan; capacity policy is not part of "
               "the surface.";
    } else if (receiverName == "Map") {
        hint = "Hint: a Map has insert(key, value), get(ref key), "
               "get_mut(ref key), contains(ref key), "
               "remove(ref key), clear(), reserve(additional), "
               "try_reserve(additional), shrink_to_fit(), len(), "
               "is_empty() and scan; capacity policy is not part of "
               "the surface.";
    } else if (receiverName == "Queue") {
        hint = "Hint: a Queue has push(value), try_push(value), pop(), "
               "clear(), truncate(n), reserve(additional), "
               "try_reserve(additional), shrink_to_fit(), len(), "
               "is_empty() and scan; capacity policy is not part of "
               "the surface.";
    } else {
        hint = "Hint: use the supported methods on `" + receiverName + "` instead.";
    }
    return call + " is not available in Cat yet, so it cannot be used. " + hint;
}

std::string collectionUseHint(const std::string& receiverName) {
    // Set/Map/Queue have a minimal method surface and no index or
    // membership operator: name the one way that exists instead
    // of leaving a bare rejection with no way forward.
    if (receiverName == "Set") {
        return " Hint: a `Set` is not indexed; test membership with "
               "`values.contains(ref value)`, add with "
               "`values.insert(value)`, remove with "
               "`values.remove(ref value)`, empty it with "
               "`values.clear()`, or walk it in insertion "
               "order with `scan item over values` (each item is "
               "`ref T`).";
    }
    if (receiverName == "Map") {
        return " Hint: a `Map` is not indexed; read with "
               "`values.get(ref key)` (a `Maybe[ref V]` borrow of "
               "the stored value), mutate the stored value in "
               "place with `values.get_mut(ref key)` (a "
               "`Maybe[ref mut V]` borrow; the key stays "
               "read-only), test with "
               "`values.contains(ref key)`, write with "
               "`values.insert(key, value)`, remove with "
               "`values.remove(ref key)`, empty it with "
               "`values.clear()`, or walk it in insertion "
               "order with `scan entry over values` (`entry.0` is "
               "`ref K`, `entry.1` is `ref V`).";
    }
    if (receiverName == "Queue") {
        return " Hint: a `Queue` is not indexed; add with "
               "`values.push(value)`, take the front with "
               "`values.pop()` (a `Maybe[T]`, first in first out), "
               "empty it with `values.clear()`, or walk it front "
               "to back with `scan item over values` (each item "
               "is `ref T`).";
    }
    return "";
}

namespace {

// A spelling one step from a method this receiver really has
// (`lenght` for `len`, `contain` for `contains`) is a typo, not
// a request for a removed feature: name the method instead of
// lecturing about the generic surface. Candidates are the
// receiver's ratified builtin methods plus the element-shaped
// collection/arena methods resolved outside the spec table.
// A candidate matches within edit distance 2, or when one
// spelling is a prefix of the other (`lenght`/`length` both
// start with the real `len`, distance 3). Deterministic: best
// distance, then longest candidate, then alphabetical.
std::string typoMethodSuggestion(
    const std::string& receiverName,
    const std::string& methodName) {
    std::set<std::string> candidates;
    for (const auto& spec : builtinMethodSpecs()) {
        if (spec.receiverName == receiverName && !spec.unratified) {
            candidates.insert(spec.methodName);
        }
    }
    const auto addAll = [&candidates](std::initializer_list<const char*> names) {
        for (const char* name : names) candidates.insert(name);
    };
    if (receiverName == "Vec") {
        addAll({"push", "try_push", "pop", "replace", "span", "try_span"});
    } else if (receiverName == "Array") {
        addAll({"replace", "span", "try_span"});
    } else if (receiverName == "Set") {
        addAll({"insert", "contains", "remove"});
    } else if (receiverName == "Map") {
        addAll({"insert", "get", "get_mut", "contains", "remove"});
    } else if (receiverName == "Queue") {
        addAll({"push", "pop"});
    } else if (receiverName == "Arena" || receiverName == "Pool") {
        addAll({"alloc", "try_alloc", "get", "get_mut", "try_get",
                "try_get_mut", "reset"});
    }
    const auto distance = [](const std::string& a, const std::string& b) {
        std::vector<size_t> row(b.size() + 1);
        for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
        for (size_t i = 1; i <= a.size(); ++i) {
            size_t diagonal = row[0];
            row[0] = i;
            for (size_t j = 1; j <= b.size(); ++j) {
                const size_t above = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1,
                                   diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
                diagonal = above;
            }
        }
        return row[b.size()];
    };
    std::string best;
    size_t bestDistance = 0;
    for (const std::string& candidate : candidates) {
        if (candidate == methodName) continue;
        const bool prefix =
            (candidate.size() >= 3 &&
             methodName.starts_with(candidate)) ||
            (methodName.size() >= 3 &&
             candidate.starts_with(methodName));
        const size_t d = distance(methodName, candidate);
        // Short names are one edit from unrelated methods
        // (`values.get()` is not a typo of `len()`); only a
        // prefix or a single edit suggests those.
        const size_t maxDistance = candidate.size() <= 3 ? 1 : 2;
        if (!prefix && d > maxDistance) continue;
        if (best.empty() || d < bestDistance ||
            (d == bestDistance && candidate.size() > best.size())) {
            best = candidate;
            bestDistance = d;
        }
    }
    if (best.empty()) return "";
    return " Hint: did you mean `" + best + "()`? `" + receiverName +
           "` has no method `" + methodName + "`; check the spelling.";
}

} // namespace

std::string nearMissMethodHint(
    const std::string& receiverName,
    const std::string& methodName) {
    // `Set` has no `get_mut` by design (ratified design decision, 2026-12-26):
    // the element is the key, so a mutable borrow of it could
    // change the value its stored hash was computed from and
    // the element would never be found again. Name that reason
    // and the one legal way to change an element instead of a
    // generic surface lecture. `Map.get_mut` exists because
    // only the value is borrowed; the key stays read-only.
    if (receiverName == "Set" && methodName == "get_mut") {
        return " Hint: a `Set` has no `get_mut`: the element is "
               "the key, and mutating it in place would corrupt "
               "the hash it is stored under. Test with "
               "`values.contains(ref value)`, or change an "
               "element with `values.remove(ref old)` followed "
               "by `values.insert(new)`; `Map.get_mut(ref key)` "
               "exists because only the value is borrowed there.";
    }
    // Confined byte-buffer producers exist only on byte
    // storage: `as_bytes()` on Vec[UInt8]/Span[UInt8]/
    // Array[UInt8, N]/Str/String, `as_mut_bytes()` only on
    // owned mutable Vec[UInt8]/Array[UInt8, N]. A Span is a
    // read-only view and text carries a UTF-8 invariant, so
    // neither can lend mutable bytes to foreign code.
    if (methodName == "as_mut_bytes" &&
        (receiverName == "Span" || receiverName == "Str" ||
         receiverName == "String")) {
        return " Hint: `" + receiverName +
               "` cannot lend mutable bytes to foreign code: " +
               std::string(receiverName == "Span"
                               ? "a `Span` is a read-only borrowed "
                                 "view; lend from the owning "
                                 "`Vec[UInt8]` / `Array[UInt8, N]` "
                                 "with `owner.as_mut_bytes()`"
                               : "text is UTF-8 and foreign writes "
                                 "could break that invariant; use "
                                 "an owned `Vec[UInt8]` buffer with "
                                 "`buffer.as_mut_bytes()`") +
               ", or borrow read-only with `as_bytes()` where "
               "that form exists.";
    }
    if ((methodName == "as_bytes" || methodName == "as_mut_bytes") &&
        (receiverName == "Vec" || receiverName == "Span" ||
         receiverName == "Array")) {
        return " Hint: `" + methodName +
               "` exists only on byte storage "
               "(`Vec[UInt8]`, `Span[UInt8]`, "
               "`Array[UInt8, N]`, and read-only on "
               "`Str`/`String`): other element types have no "
               "proven byte layout to lend to foreign code. "
               "Convert the elements into a `Vec[UInt8]` first.";
    }
    if (receiverName == "Queue" && methodName == "get_mut") {
        return " Hint: a `Queue` has no `get_mut`: elements "
               "leave from the front with `values.pop()` (a "
               "must-use `Maybe[T]`) and new ones join at the "
               "back with `values.push(value)`; walk it read-only "
               "with `scan item over values`.";
    }
    // Text search lives on the borrowed view, not the owner:
    // `String` has no starts_with/ends_with/contains/get of its
    // own, the `Str` from as_str() does.
    // to_string copies a borrowed Str into an owned String
    // (ratified design decision, 2026-12-23); a String is already owned, so its
    // copy is clone() -- one way per job, no second spelling.
    if (receiverName == "String" && methodName == "to_string") {
        return " Hint: `to_string` copies a borrowed `Str` into an "
               "owned `String`; this value is already owned, so copy "
               "it with `text.clone()`, or borrow first with "
               "`text.as_str().to_string()`.";
    }
    if (receiverName == "String" &&
        (methodName == "starts_with" || methodName == "ends_with" ||
         methodName == "contains" || methodName == "get")) {
        return " Hint: `" + methodName +
               "` is a `Str` method; borrow the text first with "
               "`text.as_str()." +
               methodName + "(...)`.";
    }
    // truncate keeps the front n of an ordered collection
    // (Vec/Queue, D5); a Map/Set has no tail, so the tutor
    // names the removal forms that exist instead of inventing
    // an insertion-order truncation nobody ratified.
    if (methodName == "truncate" &&
        (receiverName == "Map" || receiverName == "Set")) {
        return " Hint: a `" + receiverName +
               "` has no `truncate`: it is not an ordered tail "
               "to cut. Remove one entry with "
               "`values.remove(ref key)`, or empty it with "
               "`values.clear()` (capacity is kept for reuse); "
               "`truncate(n)` exists on `Vec` and `Queue`.";
    }
    // Removed at 0.4 ratification, not staged: has_capacity
    // (ambiguous) and Map/Set/Queue capacity (internal policy).
    // Tutor the spelling that exists; the names are not promises.
    if (methodName == "has_capacity") {
        if (receiverName == "String" || receiverName == "Vec") {
            return " Hint: there is no `has_capacity`; compare "
                   "`value.capacity() >= n` for allocated room, or "
                   "`value.len()` for the current size.";
        }
        return " Hint: there is no `has_capacity`; capacity policy "
               "is not part of the surface. Use `value.len()` for "
               "the current size.";
    }
    if (methodName == "capacity" &&
        (receiverName == "Map" || receiverName == "Set" ||
         receiverName == "Queue")) {
        return " Hint: `" + receiverName +
               "` has no `capacity()`: hash-table capacity is "
               "internal and not part of the surface. Use "
               "`value.len()` for the current size.";
    }
    // A typo of a real method is tutored as a typo before any
    // generic surface lecture: `text.lenght()` means `len()`,
    // not a byte-position method (integration batch 28).
    if (const std::string typo =
            typoMethodSuggestion(receiverName, methodName);
        !typo.empty()) {
        return typo;
    }
    if (const std::string collection = collectionUseHint(receiverName);
        !collection.empty()) {
        return collection;
    }
    // Any unknown method on an owning collection gets the same
    // generic tutor (PRD section 22 point 4): sub-views are spans
    // taken from the owner. No removed sub-view name is
    // special-cased; the diagnostic only echoes the caller's own
    // spelling. A Str/String receiver falls through to the
    // generic text tutor below, and a Span receiver to the
    // generic span tutor.
    if (receiverName == "Vec" || receiverName == "Array") {
        return " Hint: take a sub-span from the owner with "
               "`values.span(start, end)` (traps out of range) or "
               "`values.try_span(start, end)` (returns "
               "`Maybe[Span[T]]`), or use `len()`, `is_empty()`, "
               "indexing and `scan` on the collection directly.";
    }
    // Any unknown method on a Span gets the same generic tutor:
    // sub-spans are made from the owning collection, never from
    // the span itself (PRD section 22 point 4).
    if (receiverName == "Span") {
        return " Hint: a `Span` is a borrowed view; take a "
               "sub-span from the owning collection with "
               "`values.span(start, end)` (traps out of range) "
               "or `values.try_span(start, end)` (returns "
               "`Maybe[Span[T]]`), or index/`scan` this span "
               "directly.";
    }
    // Any other unknown method on text gets the same generic
    // tutor: Cat has no byte-position methods on text (ratified design decision,
    // 2026-12-20, names removed from the active surface
    // 2026-12-23), so the ways that exist are whole-text search,
    // an explicit byte walk, and byte-range views. The hint
    // never names a removed method as a feature; the diagnostic
    // itself only echoes the caller's own spelling.
    if (receiverName == "Str" || receiverName == "String") {
        return " Hint: text is UTF-8 and a byte position is not a "
               "character position, so Cat has no byte-position "
               "methods on text. Compare whole text with "
               "`starts_with`/`ends_with`/`contains` on a `Str` "
               "view" +
               std::string(receiverName == "String"
                               ? " (borrow first with `text.as_str()`)"
                               : "") +
               ", walk the bytes explicitly with "
               "`scan byte over text { ... }` (each item is a "
               "`UInt8`), or take a byte-range view "
               "`text[start..end]`" +
               std::string(receiverName == "String"
                               ? " on the borrowed view."
                               : ".");
    }
    return "";
}

} // namespace claw::frontend::builtin_methods
