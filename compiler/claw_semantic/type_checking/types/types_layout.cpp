#include "claw_semantic/type_checking/types/types_internal.h"

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <utility>

namespace claw::frontend {

using namespace types_detail;

namespace types_detail {

// roundUp with overflow detection: a layout size near the target
// limit must resolve to "no layout", never wrap to a small size
// that later passes an Array[T, N] byte-size guard.
std::optional<size_t> roundUpChecked(size_t value, size_t align) {
    if (align <= 1) {
        return value;
    }
    const size_t remainder = value % align;
    if (remainder == 0) {
        return value;
    }
    const size_t padding = align - remainder;
    if (value > std::numeric_limits<size_t>::max() - padding) {
        return std::nullopt;
    }
    return value + padding;
}

// Stored slot stride of one element/payload in inline storage
// (Array[T, N] elements, Pool[T, N] slots): max(size, 1) rounded
// to alignment, so a zero-size type (Unit, an empty shape, a
// shape of only zero-size fields; ratified design decision, 2026-12-25) occupies
// the internal one-byte dummy slot and every other type strides
// by its size. This is the frontend mirror of the backend's
// direct_slot_stride (admission.h) -- the single stride rule
// every container shares; the dummy byte is representation
// only, never a value the program can observe, and unique
// element addresses are not promised.
std::optional<size_t> storedSlotStrideBytes(const TypeLayoutInfo& layout) {
    return roundUpChecked(
        std::max<size_t>(layout.sizeBytes, 1),
        std::max<size_t>(layout.alignBytes, 1));
}

struct AggregateLayoutBuilder {
    TypeLayoutInfo layout;

    bool pushField(const std::string& name, const ResolvedType& type, const TypeLayoutInfo& fieldLayout) {
        const auto offset = roundUpChecked(layout.sizeBytes, fieldLayout.alignBytes);
        if (!offset.has_value() ||
            *offset > std::numeric_limits<size_t>::max() - fieldLayout.sizeBytes) {
            return false;
        }
        layout.fields.push_back(LayoutFieldInfo{name, type, *offset, fieldLayout.sizeBytes, fieldLayout.alignBytes});
        layout.sizeBytes = *offset + fieldLayout.sizeBytes;
        layout.alignBytes = std::max(layout.alignBytes, fieldLayout.alignBytes);
        return true;
    }

    bool finalize() {
        const auto size = roundUpChecked(layout.sizeBytes, layout.alignBytes);
        if (!size.has_value()) {
            return false;
        }
        layout.sizeBytes = *size;
        return true;
    }
};


class LayoutComputer {
public:
    LayoutComputer(const AnalysisResult& analysis, const TargetSpec& target,
                   bool enforceSizeCap = true)
        : analysis(analysis), target(target), enforceSizeCap(enforceSizeCap) {}

    // Memoized, budgeted entry: Pair[T]{a:T,b:T} nested to depth d
    // otherwise expands 2^d layouts. Caps reject crafted annotations
    // instead of hanging the compiler.
    std::optional<TypeLayoutInfo> compute(const ResolvedType& type) {
        const std::string key = type.describeQualified();
        if (const auto found = cache.find(key); found != cache.end()) {
            return found->second;
        }
        if (depth >= 128 || ++expansions > 200000) {
            return std::nullopt;
        }
        ++depth;
        std::optional<TypeLayoutInfo> result = computeInner(type);
        --depth;
        if (enforceSizeCap && result.has_value() && result->sizeBytes > 16 * 1024 * 1024) {
            result = std::nullopt;
        }
        cache.emplace(key, result);
        return result;
    }

private:
    std::optional<TypeLayoutInfo> computeInner(const ResolvedType& type) {
        if (type.isUnknown() || type.isOpaqueExternal()) {
            return std::nullopt;
        }

        if (type.isView() && type.name == "Str") {
            return computeBuiltin(type);
        }

        if (type.isView()) {
            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-view";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::View;
            layout.passKind = AbiPassKind::Borrow;
            layout.ffiStable = false;
            layout.sizeBytes = pointerSizeBytes(target);
            layout.alignBytes = pointerSizeBytes(target);
            return layout;
        }

        if (type.name == "Tuple") {
            return computeTuple(type);
        }

        if (type.name == "Array") {
            return computeFixedArray(type);
        }

        if (type.name == "Pool") {
            return computePool(type);
        }

        if (auto layout = computeBuiltin(type)) {
            return layout;
        }

        if (findShape(type) != nullptr) {
            return computeShape(type);
        }
        if (findChoice(type) != nullptr) {
            return computeChoice(type);
        }

        return std::nullopt;
    }

    const AnalysisResult& analysis;
    const TargetSpec& target;
    // The 16 MiB cap keeps materialized layouts (MIR/backend)
    // bounded; stride queries for the Array[T, N] overflow guard
    // disable it so huge-but-legal element layouts stay exact.
    // Checked arithmetic above keeps uncapped sizes from wrapping.
    bool enforceSizeCap;
    std::vector<std::string> stack;
    std::unordered_map<std::string, std::optional<TypeLayoutInfo>> cache;
    int depth = 0;
    long expansions = 0;

    AbiPassKind classifyAggregatePass(const TypeLayoutInfo& layout) const {
        if (layout.isTemplate) {
            return AbiPassKind::Indirect;
        }
        if (layout.kind == TypeLayoutKind::View) {
            return AbiPassKind::Borrow;
        }
        if (layout.kind == TypeLayoutKind::Scalar) {
            return layout.sizeBytes == 0 ? AbiPassKind::Void : AbiPassKind::Scalar;
        }
        if (layout.kind == TypeLayoutKind::Pointer || layout.kind == TypeLayoutKind::OpaqueHandle) {
            return AbiPassKind::Direct;
        }
        const size_t directThreshold = pointerSizeBytes(target) * 2;
        return layout.sizeBytes <= directThreshold && layout.alignBytes <= pointerSizeBytes(target)
            ? AbiPassKind::Direct
            : AbiPassKind::Indirect;
    }

    std::optional<TypeLayoutInfo> computeTuple(const ResolvedType& type) {
        if (type.params.empty()) {
            return std::nullopt;
        }

        TypeLayoutInfo layout;
        layout.typeName = type.describe();
        layout.repr = "claw-internal";
        layout.abi = "claw";
        layout.kind = TypeLayoutKind::Aggregate;
        layout.ffiStable = false;
        layout.alignBytes = 1;

        AggregateLayoutBuilder builder;
        builder.layout = layout;
        for (size_t i = 0; i < type.params.size(); ++i) {
            const ResolvedType& elementType = type.params[i];
            if (hasGenericPlaceholder(elementType)) {
                builder.layout.kind = TypeLayoutKind::Template;
                builder.layout.isTemplate = true;
                builder.layout.fields.push_back(LayoutFieldInfo{
                    std::to_string(i), elementType, 0, 0, 1});
                continue;
            }
            const auto elementLayout = compute(elementType);
            if (!elementLayout.has_value()) {
                return std::nullopt;
            }
            if (!builder.pushField(std::to_string(i), elementType, *elementLayout)) {
                return std::nullopt;
            }
        }

        if (!builder.layout.isTemplate) {
            if (!builder.finalize()) {
                return std::nullopt;
            }
            builder.layout.passKind = classifyAggregatePass(builder.layout);
        } else {
            builder.layout.passKind = AbiPassKind::Indirect;
        }
        return builder.layout;
    }

    // Array[T, N] inline layout for unrestricted T (PRD section
    // 22 point 5): N element slots at element stride. A cycle
    // through Array has no finite layout and resolves to nullopt
    // via the depth/expansion caps (sema names the cycle first).
    std::optional<TypeLayoutInfo> computeFixedArray(const ResolvedType& type) {
        if (type.params.size() != 2) {
            return std::nullopt;
        }
        const auto length = parseFixedArrayLength(type.params[1].name);
        if (!length.has_value() || *length == 0) {
            return std::nullopt;
        }
        const auto elementLayout = compute(type.params.front());
        if (!elementLayout.has_value() || elementLayout->isTemplate) {
            return std::nullopt;
        }
        const auto stride = storedSlotStrideBytes(*elementLayout);
        if (!stride.has_value()) {
            return std::nullopt;
        }
        const auto byteSize = fixedArrayByteSize(*length, *stride, target);
        if (!byteSize.has_value()) {
            return std::nullopt;
        }

        TypeLayoutInfo layout;
        layout.typeName = type.describe();
        layout.repr = "claw-internal";
        layout.abi = "claw";
        layout.kind = TypeLayoutKind::Aggregate;
        layout.ffiStable = false;
        layout.sizeBytes = *byteSize;
        layout.alignBytes = elementLayout->alignBytes;
        layout.passKind = classifyAggregatePass(layout);
        return layout;
    }

    // Pool[T, N] inline layout (the native lowering mirrors this
    // model exactly): a header of owning tag,
    // generation and live length (one word each, matching Id[T]),
    // then N payload slots at payload stride. Slots past the live
    // length hold no T; drop/reset walk only the live prefix in
    // reverse order. A payload cycle through Pool has no finite
    // layout and resolves to nullopt via the shape stack guard.
    std::optional<TypeLayoutInfo> computePool(const ResolvedType& type) {
        if (type.params.size() != 2) {
            return std::nullopt;
        }
        const auto capacity = parseFixedArrayLength(type.params[1].name);
        if (!capacity.has_value() || *capacity == 0) {
            return std::nullopt;
        }
        const auto payloadLayout = compute(type.params.front());
        if (!payloadLayout.has_value() || payloadLayout->isTemplate) {
            return std::nullopt;
        }
        const size_t word = pointerSizeBytes(target);
        const auto stride = storedSlotStrideBytes(*payloadLayout);
        if (!stride.has_value()) {
            return std::nullopt;
        }
        const auto slotsSize = fixedArrayByteSize(*capacity, *stride, target);
        if (!slotsSize.has_value()) {
            return std::nullopt;
        }
        TypeLayoutInfo layout;
        layout.typeName = type.describe();
        layout.repr = "claw-pool";
        layout.abi = "claw";
        layout.kind = TypeLayoutKind::Aggregate;
        layout.ffiStable = false;
        layout.alignBytes = std::max(word, payloadLayout->alignBytes);
        const size_t headerSize = roundUp(word * 3, layout.alignBytes);
        if (*slotsSize > std::numeric_limits<size_t>::max() - headerSize) {
            return std::nullopt;
        }
        const auto poolSize = roundUpChecked(headerSize + *slotsSize, layout.alignBytes);
        if (!poolSize.has_value()) {
            return std::nullopt;
        }
        layout.sizeBytes = *poolSize;
        layout.fields.push_back(LayoutFieldInfo{"arena_tag", makeUnknownType("USize"), 0, word, word});
        layout.fields.push_back(LayoutFieldInfo{"generation", makeUnknownType("USize"), word, word, word});
        layout.fields.push_back(LayoutFieldInfo{"len", makeUnknownType("USize"), word * 2, word, word});
        layout.fields.push_back(LayoutFieldInfo{
            "elements", type.params.front(), headerSize, *slotsSize,
            payloadLayout->alignBytes});
        layout.passKind = classifyAggregatePass(layout);
        return layout;
    }

    std::optional<TypeLayoutInfo> computeBuiltin(const ResolvedType& type) {
        if (type.name == "Range") {
            if (type.params.size() != 1 || !isSupportedRangeElementType(type.params.front())) {
                return std::nullopt;
            }
            ResolvedType boolType;
            boolType.name = "Bool";
            boolType.category = TypeCategory::Plain;
            const auto boundLayout = compute(type.params.front());
            const auto inclusiveLayout = compute(boolType);
            if (!boundLayout.has_value() || !inclusiveLayout.has_value()) {
                return std::nullopt;
            }

            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-internal";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::Aggregate;
            layout.ffiStable = false;
            layout.alignBytes = 1;
            AggregateLayoutBuilder builder;
            builder.layout = layout;
            if (!builder.pushField("start", type.params.front(), *boundLayout) ||
                !builder.pushField("end", type.params.front(), *boundLayout) ||
                !builder.pushField("inclusive", boolType, *inclusiveLayout) ||
                !builder.finalize()) {
                return std::nullopt;
            }
            builder.layout.passKind = classifyAggregatePass(builder.layout);
            return builder.layout;
        }
        if (type.name == "Unit") return scalarLayout(type.describe(), 0, 1);
        if (type.name == "Bool") return scalarLayout(type.describe(), 1, 1);
        if (type.name == "Int8" || type.name == "UInt8") return scalarLayout(type.describe(), 1, 1);
        if (type.name == "Int16" || type.name == "UInt16") return scalarLayout(type.describe(), 2, 2);
        if (type.name == "Char" || type.name == "Int32" || type.name == "UInt32" || type.name == "Float32") return scalarLayout(type.describe(), 4, 4);
        if (type.name == "Int64" || type.name == "UInt64" || type.name == "Float64" || type.name == "USize") {
            return scalarLayout(type.describe(), 8, 8);
        }
        if (type.name == "Int128" || type.name == "UInt128" || type.name == "Float128") return scalarLayout(type.describe(), 16, 16);

        if (type.name == "ArenaError" && findChoice(type) == nullptr) {
            // No declaration in this analysis (the builtin choice is
            // normally injected): tag-only layout, matching the
            // declared choice's { i32 } storage.
            return scalarLayout(type.describe(), 4, 4);
        }
        if (type.name == "ArenaError") {
            // Declared builtin choice: the layout must carry the
            // three payload-less variants so both backends agree on
            // the tag indices the user picks on.
            return std::nullopt;
        }
        if (type.name == "Id") {
            // Plain handle: owning-arena tag, generation and slot, one
            // USize each. Equality compares all three words.
            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-arena-id";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::Aggregate;
            layout.ffiStable = false;
            layout.alignBytes = pointerSizeBytes(target);
            layout.sizeBytes = pointerSizeBytes(target) * 3;
            layout.fields.push_back(LayoutFieldInfo{"arena_tag", makeUnknownType("USize"), 0, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"generation", makeUnknownType("USize"), pointerSizeBytes(target), pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"index", makeUnknownType("USize"), pointerSizeBytes(target) * 2, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.passKind = classifyAggregatePass(layout);
            return layout;
        }
        if (type.name == "Addr" || type.name == "RawPtr" || type.name == "RawMut") {
            return pointerLayout(type.describe(), target, true, TypeLayoutKind::Pointer, AbiPassKind::Direct);
        }
        if (type.name == "Fn") {
            // A closure value is a fat pointer: the code pointer of
            // the outlined body thunk plus the capture environment
            // pointer (null when nothing is captured).
            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-function";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::Aggregate;
            layout.ffiStable = false;
            layout.alignBytes = pointerSizeBytes(target);
            layout.sizeBytes = pointerSizeBytes(target) * 2;
            layout.fields.push_back(LayoutFieldInfo{"code", makeUnknownType("RawPtr"), 0, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"env", makeUnknownType("RawPtr"), pointerSizeBytes(target), pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.passKind = classifyAggregatePass(layout);
            return layout;
        }
        if (type.name == "CStr") {
            return pointerLayout(type.describe(), target, true, TypeLayoutKind::Pointer, AbiPassKind::Direct, "claw-cstr");
        }
        if (type.name == "OwnedCStr" || type.name == "Arena" || type.name == "Anchor") {
            return pointerLayout(type.describe(), target, false, TypeLayoutKind::OpaqueHandle, AbiPassKind::Direct, "claw-handle");
        }
        if (type.name == "Str" || type.name == "Span") {
            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-slice";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::Slice;
            layout.ffiStable = false;
            layout.alignBytes = pointerSizeBytes(target);
            layout.sizeBytes = pointerSizeBytes(target) * 2;
            layout.fields.push_back(LayoutFieldInfo{"data", makeUnknownType("RawPtr"), 0, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"len", makeUnknownType("USize"), pointerSizeBytes(target), pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.passKind = classifyAggregatePass(layout);
            return layout;
        }
        if (type.name == "String") {
            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-string";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::Buffer;
            layout.ffiStable = false;
            layout.alignBytes = pointerSizeBytes(target);
            layout.sizeBytes = pointerSizeBytes(target) * 3;
            layout.fields.push_back(LayoutFieldInfo{"data", makeUnknownType("RawPtr"), 0, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"len", makeUnknownType("USize"), pointerSizeBytes(target), pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"cap", makeUnknownType("USize"), pointerSizeBytes(target) * 2, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.passKind = classifyAggregatePass(layout);
            return layout;
        }
        if (type.name == "Vec" || type.name == "Set" ||
            type.name == "Map" || type.name == "Queue") {
            // Set/Map/Queue share the Vec {ptr, len, cap} buffer
            // header (insertion-order storage, 24 Des 2026), so a
            // shape field of those types lays out exactly like a
            // Vec field instead of an 8-byte opaque handle.
            TypeLayoutInfo layout;
            layout.typeName = type.describe();
            layout.repr = "claw-buffer";
            layout.abi = "claw";
            layout.kind = TypeLayoutKind::Buffer;
            layout.ffiStable = false;
            layout.alignBytes = pointerSizeBytes(target);
            layout.sizeBytes = pointerSizeBytes(target) * 3;
            layout.fields.push_back(LayoutFieldInfo{"data", makeUnknownType("RawPtr"), 0, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"len", makeUnknownType("USize"), pointerSizeBytes(target), pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.fields.push_back(LayoutFieldInfo{"cap", makeUnknownType("USize"), pointerSizeBytes(target) * 2, pointerSizeBytes(target), pointerSizeBytes(target)});
            layout.passKind = classifyAggregatePass(layout);
            return layout;
        }

        return std::nullopt;
    }

    const ShapeInfo* findShape(const ResolvedType& type) const {
        if (!type.nominalIdentity.empty()) {
            const auto it = analysis.shapesByIdentity.find(type.nominalIdentity);
            return it != analysis.shapesByIdentity.end() ? &it->second : nullptr;
        }
        const auto it = analysis.shapesByName.find(type.name);
        return it != analysis.shapesByName.end() ? &it->second : nullptr;
    }

    const ChoiceInfo* findChoice(const ResolvedType& type) const {
        if (!type.nominalIdentity.empty()) {
            const auto it = analysis.choicesByIdentity.find(type.nominalIdentity);
            return it != analysis.choicesByIdentity.end() ? &it->second : nullptr;
        }
        const auto it = analysis.choicesByName.find(type.name);
        return it != analysis.choicesByName.end() ? &it->second : nullptr;
    }

    std::optional<TypeLayoutInfo> computeShape(const ResolvedType& type) {
        const ShapeInfo* found = findShape(type);
        if (found == nullptr) {
            return std::nullopt;
        }
        const auto& shape = *found;

        TypeLayoutInfo layout;
        layout.typeName = type.describe();
        layout.repr = "claw-internal";
        layout.abi = "claw";
        layout.kind = TypeLayoutKind::Aggregate;
        layout.ffiStable = false;
        layout.alignBytes = 1;

        if (!shape.typeParams.empty() && shape.typeParams.size() != type.params.size()) {
            layout.kind = TypeLayoutKind::Template;
            layout.isTemplate = true;
            layout.passKind = AbiPassKind::Indirect;
            return layout;
        }

        const std::string key = canonicalTypeKey(type);
        if (std::find(stack.begin(), stack.end(), key) != stack.end()) {
            return std::nullopt;
        }

        const auto bindings = buildTypeBindings(shape.typeParams, type.params);
        stack.push_back(key);

        AggregateLayoutBuilder builder;
        builder.layout = layout;
        for (const auto& fieldName : shape.fieldOrder) {
            const auto fieldIt = shape.fields.find(fieldName);
            if (fieldIt == shape.fields.end()) {
                continue;
            }
            const ResolvedType fieldType = substituteType(fieldIt->second, bindings);
            if (hasGenericPlaceholder(fieldType)) {
                builder.layout.kind = TypeLayoutKind::Template;
                builder.layout.isTemplate = true;
                builder.layout.passKind = AbiPassKind::Indirect;
                builder.layout.fields.push_back(LayoutFieldInfo{fieldName, fieldType, 0, 0, 1});
                continue;
            }
            const auto fieldLayout = compute(fieldType);
            if (!fieldLayout.has_value()) {
                stack.pop_back();
                return std::nullopt;
            }
            if (!builder.pushField(fieldName, fieldType, *fieldLayout)) {
                stack.pop_back();
                return std::nullopt;
            }
        }
        stack.pop_back();

        if (!builder.layout.isTemplate) {
            if (!builder.finalize()) {
                return std::nullopt;
            }
            builder.layout.passKind = classifyAggregatePass(builder.layout);
        }
        return builder.layout;
    }

    std::optional<TypeLayoutInfo> computeChoice(const ResolvedType& type) {
        const ChoiceInfo* found = findChoice(type);
        if (found == nullptr) {
            return std::nullopt;
        }
        const auto& choice = *found;

        TypeLayoutInfo layout;
        layout.typeName = type.describe();
        layout.repr = "claw-internal";
        layout.abi = "claw";
        layout.kind = TypeLayoutKind::Tagged;
        layout.ffiStable = false;
        layout.tagSizeBytes = 4;
        layout.alignBytes = 4;

        if (!choice.typeParams.empty() && choice.typeParams.size() != type.params.size()) {
            layout.kind = TypeLayoutKind::Template;
            layout.isTemplate = true;
            layout.passKind = AbiPassKind::Indirect;
            return layout;
        }

        const std::string key = canonicalTypeKey(type);
        if (std::find(stack.begin(), stack.end(), key) != stack.end()) {
            return std::nullopt;
        }

        const auto bindings = buildTypeBindings(choice.typeParams, type.params);
        stack.push_back(key);

        size_t maxPayloadSize = 0;
        size_t maxPayloadAlign = 1;
        for (const auto& variantName : choice.variantOrder) {
            const auto variantIt = choice.variants.find(variantName);
            if (variantIt == choice.variants.end()) {
                continue;
            }

            LayoutVariantInfo variant;
            variant.name = variantName;
            size_t payloadSize = 0;
            size_t payloadAlign = 1;
            for (size_t i = 0; i < variantIt->second.payloadTypes.size(); ++i) {
                const ResolvedType payloadType = substituteType(variantIt->second.payloadTypes[i], bindings);
                if (hasGenericPlaceholder(payloadType)) {
                    layout.kind = TypeLayoutKind::Template;
                    layout.isTemplate = true;
                    variant.payloadFields.push_back(LayoutFieldInfo{"payload" + std::to_string(i), payloadType, 0, 0, 1});
                    continue;
                }
                const auto payloadLayout = compute(payloadType);
                if (!payloadLayout.has_value()) {
                    stack.pop_back();
                    return std::nullopt;
                }
                const auto offset = roundUpChecked(payloadSize, payloadLayout->alignBytes);
                if (!offset.has_value() ||
                    *offset > std::numeric_limits<size_t>::max() - payloadLayout->sizeBytes) {
                    stack.pop_back();
                    return std::nullopt;
                }
                variant.payloadFields.push_back(LayoutFieldInfo{
                    "payload" + std::to_string(i),
                    payloadType,
                    *offset,
                    payloadLayout->sizeBytes,
                    payloadLayout->alignBytes});
                payloadSize = *offset + payloadLayout->sizeBytes;
                payloadAlign = std::max(payloadAlign, payloadLayout->alignBytes);
            }
            if (!layout.isTemplate) {
                const auto roundedPayload = roundUpChecked(payloadSize, payloadAlign);
                if (!roundedPayload.has_value()) {
                    return std::nullopt;
                }
                payloadSize = *roundedPayload;
                variant.payloadSizeBytes = payloadSize;
                variant.payloadAlignBytes = payloadAlign;
                maxPayloadSize = std::max(maxPayloadSize, payloadSize);
                maxPayloadAlign = std::max(maxPayloadAlign, payloadAlign);
            }
            layout.variants.push_back(std::move(variant));
        }
        stack.pop_back();

        if (layout.isTemplate) {
            layout.passKind = AbiPassKind::Indirect;
            return layout;
        }

        layout.alignBytes = std::max(layout.alignBytes, maxPayloadAlign);
        const auto payloadOffset = roundUpChecked(layout.tagSizeBytes, maxPayloadAlign);
        if (!payloadOffset.has_value() ||
            *payloadOffset > std::numeric_limits<size_t>::max() - maxPayloadSize) {
            return std::nullopt;
        }
        layout.payloadOffsetBytes = *payloadOffset;
        layout.payloadSizeBytes = maxPayloadSize;
        const auto choiceSize = roundUpChecked(
            layout.payloadOffsetBytes + layout.payloadSizeBytes, layout.alignBytes);
        if (!choiceSize.has_value()) {
            return std::nullopt;
        }
        layout.sizeBytes = *choiceSize;
        for (auto& variant : layout.variants) {
            variant.payloadOffsetBytes = layout.payloadOffsetBytes;
        }
        layout.passKind = classifyAggregatePass(layout);
        return layout;
    }
};

} // namespace types_detail

std::optional<TypeLayoutInfo> computeTypeLayout(
    const ResolvedType& type,
    const AnalysisResult& analysis,
    const TargetSpec& target) {
    LayoutComputer computer(analysis, target);
    return computer.compute(type);
}

std::optional<size_t> fixedArrayElementStrideBytes(
    const ResolvedType& elementType,
    const AnalysisResult& analysis,
    const TargetSpec& target) {
    LayoutComputer computer(analysis, target, /*enforceSizeCap=*/false);
    const auto layout = computer.compute(elementType);
    if (!layout.has_value() || layout->isTemplate) {
        return std::nullopt;
    }
    return types_detail::storedSlotStrideBytes(*layout);
}

std::string fixedArrayOverflowDiagnostic(
    const ResolvedType& arrayType,
    size_t length,
    size_t elementStrideBytes) {
    const std::string elementName =
        arrayType.params.empty() ? std::string{"element"} : arrayType.params.front().describe();
    return "Fixed Array byte size overflows the target size limit: '" +
        arrayType.describe() + "' stores " + std::to_string(length) +
        " elements of '" + elementName + "' inline at " +
        std::to_string(elementStrideBytes) +
        " bytes each, which does not fit in the target address space. "
        "Hint: reduce the length, or keep the elements on the heap "
        "with Vec[" + elementName + "] instead of an inline Array.";
}

std::string describeTypeLayoutKind(TypeLayoutKind kind) {
    switch (kind) {
    case TypeLayoutKind::Unknown: return "unknown";
    case TypeLayoutKind::Scalar: return "scalar";
    case TypeLayoutKind::Pointer: return "pointer";
    case TypeLayoutKind::Slice: return "slice";
    case TypeLayoutKind::Buffer: return "buffer";
    case TypeLayoutKind::Aggregate: return "aggregate";
    case TypeLayoutKind::Tagged: return "tagged";
    case TypeLayoutKind::OpaqueHandle: return "opaque-handle";
    case TypeLayoutKind::Template: return "template";
    case TypeLayoutKind::View: return "view";
    }
    return "unknown";
}

std::string describeAbiPassKind(AbiPassKind kind) {
    switch (kind) {
    case AbiPassKind::Unknown: return "unknown";
    case AbiPassKind::Void: return "void";
    case AbiPassKind::Scalar: return "scalar";
    case AbiPassKind::Direct: return "direct";
    case AbiPassKind::Indirect: return "indirect";
    case AbiPassKind::Borrow: return "borrow";
    }
    return "unknown";
}

std::string describeLinkageKind(LinkageKind kind) {
    switch (kind) {
    case LinkageKind::Internal: return "internal";
    case LinkageKind::Shared: return "shared";
    case LinkageKind::Runtime: return "runtime";
    case LinkageKind::External: return "external";
    }
    return "internal";
}

} // namespace claw::frontend
