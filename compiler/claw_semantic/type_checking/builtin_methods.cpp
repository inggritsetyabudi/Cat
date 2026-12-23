#include "claw_semantic/type_checking/builtin_methods.h"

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
        // Byte-position methods on text are not part of Cat (Setya,
        // 20 Dec 2026): they force the caller to think in UTF-8
        // bytes, against Simple and PRD section 22 point 12 (text
        // is walked by explicit iteration, Char is a scalar).
        // Registered only so sema rejects each by name with the
        // scan hint; see unratifiedBuiltinMethodMessage.
        auto addByteIndexMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{
                receiverName,
                "byte_at",
                "ref",
                {makePlainType("USize")},
                makePlainType("UInt8"),
                std::nullopt,
                false,
                true});
        };
        auto addByteEdgeMethods = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "first_byte", "ref", {}, makePlainType("UInt8"), std::nullopt, false, true});
            entries.push_back(BuiltinMethodSpec{receiverName, "last_byte", "ref", {}, makePlainType("UInt8"), std::nullopt, false, true});
            entries.push_back(BuiltinMethodSpec{receiverName, "find_byte", "ref", {makePlainType("UInt8")}, makePlainType("Int64"), std::nullopt, false, true});
            entries.push_back(BuiltinMethodSpec{receiverName, "count_byte", "ref", {makePlainType("UInt8")}, makePlainType("USize"), std::nullopt, false, true});
        };
        auto addTextSearchMethods = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "starts_with", "ref", {asViewType(makeOwnedType(receiverName), "ref")}, makePlainType("Bool")});
            entries.push_back(BuiltinMethodSpec{receiverName, "ends_with", "ref", {asViewType(makeOwnedType(receiverName), "ref")}, makePlainType("Bool")});
        };
        auto addCapacityRefMethod = [&](const std::string& receiverName, bool staged = false) {
            entries.push_back(BuiltinMethodSpec{receiverName, "capacity", "ref", {}, makePlainType("USize"), std::nullopt, false, staged});
            // has_capacity: capacity policy is not ratified; rejected in sema.
            entries.push_back(BuiltinMethodSpec{receiverName, "has_capacity", "ref", {makePlainType("USize")}, makePlainType("Bool"), std::nullopt, false, true});
        };
        // clear/reserve/shrink_to_fit have no lowering and no ratified
        // contract on any collection; staged on every receiver (Vec
        // included). Vec push/try_push/pop are ratified and live in
        // lookupMethodSignature with element-shaped signatures.
        auto addClearRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "clear", "ref mut", {}, makePlainType("Unit"), std::nullopt, false, true});
        };
        auto addReserveRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "reserve", "ref mut", {makePlainType("USize")}, makePlainType("Unit"), std::nullopt, false, true});
        };
        auto addShrinkToFitRefMutMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{receiverName, "shrink_to_fit", "ref mut", {}, makePlainType("Unit"), std::nullopt, false, true});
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
        // Span.slice is not a Cat method: sub-spans are made with
        // span(a, b)/try_span(a, b) on the owning Array/Vec (PRD
        // section 22 point 4); rejected in sema with that hint.
        auto addSliceViewMethod = [&](const std::string& receiverName) {
            entries.push_back(BuiltinMethodSpec{
                receiverName,
                "slice",
                "ref",
                {makePlainType("USize"), makePlainType("USize")},
                asViewType(makeOwnedType(receiverName), "ref"),
                std::nullopt,
                true,
                true});
        };

        addSizedRefMethods("Str");
        addSizedRefMethods("String");
        addSizedRefMethods("Span");
        // Vec.len/is_empty/capacity lower natively for the plain
        // scalar or Id[T] element slice; Array.len/is_empty are
        // the compile-time N from Array[T, N] (never empty: N >= 1).
        // Map/Set types are frontend-tracked with no storage
        // lowering yet, and Queue is staged entirely, so even
        // len/is_empty are staged there.
        addSizedRefMethods("Vec");
        addSizedRefMethods("Array");
        addSizedRefMethods("Map", true);
        addSizedRefMethods("Set", true);
        addSizedRefMethods("Queue", true);

        // `as_c_str` appears only in the PRD section 15 example; its
        // semantics are not ratified (NUL-termination guarantee vs
        // copy, interior NUL policy, ownership/lifetime/mutability
        // of the result). Registered staged on text receivers so
        // sema rejects it by name with that boundary instead of a
        // generic missing-method error; no CStr value can be
        // produced until Setya ratifies those points.
        for (const std::string receiverName : {"Str", "String"}) {
            entries.push_back(BuiltinMethodSpec{
                receiverName, "as_c_str", "ref", {},
                makePlainType("CStr"), std::nullopt, false, true});
        }

        addByteIndexMethod("Str");
        addByteEdgeMethods("Str");
        addTextSearchMethods("Str");

        addCapacityRefMethod("String");
        entries.push_back(BuiltinMethodSpec{"String", "as_str", "ref", {}, makeStrViewType(), std::nullopt, true});
        entries.push_back(BuiltinMethodSpec{"String", "clone", "ref", {}, makeOwnedType("String")});
        // Str/String conversion pair (Setya, 2026-12-23): as_str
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
        entries.push_back(BuiltinMethodSpec{"Str", "contains_byte", "ref", {makePlainType("UInt8")}, makePlainType("Bool"), std::nullopt, false, true});

        ResolvedType int32Type = makePlainType("Int32");
        ResolvedType byteRange = makePlainType("Range");
        byteRange.params.push_back(int32Type);
        ResolvedType safeStrRange = makePlainType("Maybe");
        safeStrRange.params.push_back(asViewType(makeOwnedType("Str"), "ref"));
        entries.push_back(BuiltinMethodSpec{
            "Str", "get", "ref", {byteRange}, safeStrRange, std::nullopt, true});

        addSliceViewMethod("Span");

        for (const std::string integerType :
             {"Int8", "Int16", "Int32", "Int64", "Int128",
              "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize"}) {
            addIntegerArithmeticMethods(integerType);
        }

        addCapacityRefMethod("Vec");
        addCapacityRefMethod("Map", true);
        addCapacityRefMethod("Set", true);
        addCapacityRefMethod("Queue", true);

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
        return entries;
    }();
    return specs;
}

std::string unratifiedBuiltinMethodMessage(
    const std::string& receiverName,
    const std::string& methodName) {
    const std::string call = "`" + receiverName + "." + methodName + "(...)`";
    std::string hint;
    if (receiverName == "Arena" && methodName == "pool") {
        return "`Arena.pool(...)` is not a constructor. Hint: the fixed-capacity "
            "profile is its own type: bind `var pool: Pool[T, N] = Pool[T, N].new()` "
            "with a compile-time capacity `N`; a full pool behaves like allocation "
            "failure (`alloc` aborts, `try_alloc` returns `None`).";
    }
    if (receiverName == "Arena" && methodName == "bump") {
        return "`Arena.bump(...)` is not part of Cat: there is no mixed-type bump "
            "arena. Hint: use one `Arena[T]` (or `Pool[T, N]`) per payload type; "
            "`alloc` aborts on allocation failure and `try_alloc` returns "
            "`Maybe[Id[T]]`.";
    }
    if (methodName.starts_with("checked_") || methodName.starts_with("wrapping_") ||
        methodName.starts_with("saturating_")) {
        return call + " is only available on integer types: `" + receiverName +
            "` has no overflow behaviour to choose. Hint: Char is a Unicode "
            "scalar value (convert with `value as UInt32` first if you need "
            "arithmetic), floats follow IEEE 754 and never panic on overflow, "
            "and Bool/Unit/text have no arithmetic; the ordinary operators "
            "panic on integer overflow in every mode.";
    }
    if (methodName == "as_c_str") {
        return call + " is not available in Cat yet: producing a "
               "`raw CStr` from Cat text is staged, because the PRD "
               "section 15 example does not ratify how NUL termination "
               "is guaranteed (copy or storage guarantee), what an "
               "interior NUL byte does, or who owns the result and "
               "whether C may write through it. Hint: keep text as "
               "`Str`/`String` and pass scalars (for example a length) "
               "across the `foreign c` boundary today; there is no "
               "implicit text-to-`raw CStr` conversion.";
    }
    if (methodName == "byte_at" || methodName == "first_byte" ||
        methodName == "last_byte" || methodName == "find_byte" ||
        methodName == "count_byte" || methodName == "contains_byte") {
        return call + " is not part of Cat: text is UTF-8, and a byte "
               "position is not a character position. Hint: walk the "
               "bytes explicitly with `scan byte over text { ... }` "
               "(each item is a `UInt8`), take a byte-range view "
               "`text[start..end]`, or compare whole text with "
               "`starts_with`/`ends_with`/`contains`.";
    } else if (receiverName == "Vec" &&
               (methodName == "truncate" || methodName == "clear" ||
                methodName == "reserve" || methodName == "shrink_to_fit")) {
        hint = "Hint: grow and shrink a Vec with push, try_push and pop today; "
               "truncate, clear, reserve and shrink_to_fit are still staged "
               "until a real need ratifies them.";
    } else if (receiverName == "Vec" || receiverName == "Map" ||
               receiverName == "Set" || receiverName == "Queue") {
        hint = "Hint: use vec[...] with len(), is_empty(), capacity(), span(), "
               "span(a, b), try_span(a, b), push(), try_push(), pop(), replace(), "
               "indexing and scan today; Set/Map storage and Queue have no "
               "native lowering yet.";
    } else if (methodName == "has_capacity") {
        hint = "Hint: use `len()` for the current size; the capacity policy behind `has_capacity` "
               "has not been decided yet.";
    } else if (methodName == "slice") {
        hint = "Hint: make a sub-span from the owning collection with "
               "`values.span(start, end)` or `values.try_span(start, end)`, "
               "or index/`scan` this span directly.";
    } else {
        hint = "Hint: use the supported methods on `" + receiverName + "` instead.";
    }
    return call + " is not available in Cat yet, so it cannot be used. " + hint;
}

std::string stagedCollectionHint(const std::string& receiverName) {
    // Set/Map types are frontend-tracked only: no storage, literal,
    // or method surface is ratified yet (the hash/equality contract
    // is still undecided), so using one as a value is not a typo to
    // fix but the staged boundary itself. Queue is staged entirely,
    // literal form included. Name that instead of leaving a bare
    // rejection with no way forward.
    if (receiverName == "Set" || receiverName == "Map") {
        return " Hint: Set/Map storage and methods are staged: no `" +
               receiverName +
               "` value can be used yet, and the hash/equality "
               "contract is not decided. Use vec[...] for an owned "
               "Vec sequence today; there is no Set or Map "
               "replacement yet.";
    }
    if (receiverName == "Queue") {
        return " Hint: Queue is staged: it has no native lowering "
               "yet and its literal form is still undecided. Use "
               "vec[...] for an owned sequence today.";
    }
    return "";
}

std::string nearMissMethodHint(
    const std::string& receiverName,
    const std::string& methodName) {
    if (const std::string staged = stagedCollectionHint(receiverName);
        !staged.empty()) {
        return staged;
    }
    // Text search lives on the borrowed view, not the owner:
    // `String` has no starts_with/ends_with/contains/get of its
    // own, the `Str` from as_str() does.
    // to_string copies a borrowed Str into an owned String
    // (Setya, 2026-12-23); a String is already owned, so its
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
    // Sub-views are spans, not slices (PRD section 22 point 4);
    // Span.slice itself is registered staged above, so this
    // covers the owning collections.
    if (methodName == "slice" &&
        (receiverName == "Vec" || receiverName == "Array")) {
        return " Hint: Cat has no `slice`; take a sub-span from "
               "the owner with `values.span(start, end)` (traps "
               "out of range) or `values.try_span(start, end)` "
               "(returns `Maybe[Span[T]]`).";
    }
    if (methodName == "slice" &&
        (receiverName == "Str" || receiverName == "String")) {
        return " Hint: Cat has no `slice` on text; take a "
               "byte-range view with `text[start..end]`" +
               std::string(receiverName == "String"
                               ? " after borrowing it with `text.as_str()`."
                               : ".");
    }
    return "";
}

} // namespace claw::frontend::builtin_methods
