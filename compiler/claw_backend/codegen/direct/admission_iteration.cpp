#include "claw_backend/codegen/direct/admission_internal.h"

#include <utility>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {
namespace {

// The admitted iterable forms and their item types, mirroring the text
// emitter's emitIterNext / materializeIterBinding dispatch.
struct IterableInfo {
    DirectTypeKind kind = DirectTypeKind::Unit; // Range, Array, Span, Vec, Set, Map, Queue or Str
    std::string stripped_type;                  // normalized, ref stripped
    std::string element_type;                   // normalized item type
    std::size_t array_length = 0;
    bool element_owned_drop = false;
};

IterableInfo require_iterable(
    FunctionContext& context, const LirValue& iterable, const std::string& role) {
    const DirectTypeInfo info = require_admitted_type(context, iterable.type, role);
    IterableInfo result;
    result.stripped_type = strip_direct_ref(info.normalized);
    const auto stripped = resolve_direct_type(context.program, result.stripped_type);
    if (!stripped.has_value()) {
        reject_admission(context.where() + ": " + role + " type '" + iterable.type +
            "' is not supported by the native backend yet.");
    }
    result.kind = stripped->kind;
    if (result.kind == DirectTypeKind::Range || result.kind == DirectTypeKind::Array ||
        result.kind == DirectTypeKind::Span || result.kind == DirectTypeKind::Vec ||
        result.kind == DirectTypeKind::Set || result.kind == DirectTypeKind::Map ||
        result.kind == DirectTypeKind::Queue) {
        // Set/Map/Queue share the Vec {ptr, len, cap} buffer;
        // Map's element is the Tuple[K, V] pair, so scan binds
        // `entry: ref Tuple[K, V]` in insertion order, Set binds
        // `ref T` in insertion order, Queue binds `ref T` FIFO.
        result.element_type = stripped->element_type;
        result.array_length = stripped->array_length;
        result.element_owned_drop =
            resolve_direct_type(context.program, result.element_type)
                .value_or(DirectTypeInfo{})
                .owned_drop;
    } else if (result.kind == DirectTypeKind::Str) {
        result.element_type = "UInt8";
    } else {
        reject_admission(context.where() + ": " + role + " type '" + iterable.type +
            "' is not an iterable type supported by the native backend yet (only Range, "
            "Array[T, N], Vec[T], Span[T], Set[T], Map[K, V] and Queue[T] over a "
            "natively resolved element, and Str).");
    }
    // A borrowed fixed array scans through its address, exactly as
    // the builder materializes it (proven by the Arena.alloc fixture).
    validate_value(context, iterable, iterable.type, role);
    return result;
}

void require_scan_shape(
    FunctionContext& context, const IterableInfo& iterable, std::string_view item_type,
    std::string_view index_name, const std::string& role) {
    // Plain elements bind by value; an owned element binds as
    // `ref T`, the element address inside the owner (PRD section
    // 22 point 5), never a moved-out copy.
    const std::string item = normalize_direct_type(item_type);
    if (iterable.element_owned_drop && item == iterable.element_type) {
        // A by-value owned item would be a shallow copy that drops
        // twice; the frontend binds owned elements as `ref T`.
        reject_admission(context.where() + ": " + role + " item type '" +
            std::string(item_type) + "' binds an owned element by value; "
            "scan binds owned elements as `ref " + iterable.element_type + "`.");
    }
    if ((iterable.kind == DirectTypeKind::Set ||
         iterable.kind == DirectTypeKind::Map ||
         iterable.kind == DirectTypeKind::Queue) &&
        item != "ref " + iterable.element_type) {
        // Set/Map/Queue scan always borrows the stored element
        // or pair; a by-value item would copy (and for owned
        // elements double-drop) instead of viewing insertion
        // order in place.
        reject_admission(context.where() + ": " + role + " item type '" +
            std::string(item_type) + "' does not bind the stored element as `ref " +
            iterable.element_type + "`.");
    }
    if (item != iterable.element_type && item != "ref " + iterable.element_type) {
        reject_admission(context.where() + ": " + role + " item type '" +
            std::string(item_type) + "' does not match iterable element type '" +
            iterable.element_type + "' (or its `ref` borrow).");
    }
    if (!index_name.empty() && iterable.kind != DirectTypeKind::Range &&
        iterable.kind != DirectTypeKind::Array) {
        // The frontend rejects indexed Str/Span scans; keep that boundary
        // explicit here instead of inventing an index binding.
        reject_admission(context.where() + ": " + role +
            " indexed scan over '" + iterable.stripped_type +
            "' is not supported by the native backend yet (only Range and Array).");
    }
}

} // namespace

void validate_scan_init(FunctionContext& context, const LirScanInitInst& init) {
    if (init.stateKey.empty() || init.itemName.empty()) {
        reject_admission(context.where() + ": scan init has an empty state key or item name.");
    }
    if (context.scan_states.contains(init.stateKey)) {
        reject_admission(context.where() + ": duplicate scan init state key '" +
            init.stateKey + "'.");
    }
    const IterableInfo iterable = require_iterable(context, init.iterable, "scan iterable");
    require_scan_shape(context, iterable, init.itemType, init.indexName, "scan init");
    const std::string item_identity = binding_identity(init.itemBindingKey, init.itemName);
    const std::string index_identity = init.indexName.empty()
        ? std::string()
        : binding_identity(init.indexBindingKey, init.indexName);
    if (!index_identity.empty() && index_identity == item_identity) {
        reject_admission(context.where() + ": scan item and index share binding identity '" +
            item_identity + "'.");
    }
    for (const std::string& identity : {item_identity, index_identity}) {
        if (identity.empty()) {
            continue;
        }
        if (context.definitions.contains(identity) ||
            !context.scan_binding_identities.insert(identity).second) {
            reject_admission(context.where() + ": scan binding identity '" + identity +
                "' collides with another definition.");
        }
    }
    ScanStateInfo state;
    state.iterable_type = iterable.stripped_type;
    state.item_type = normalize_direct_type(init.itemType);
    state.index_name = init.indexName;
    state.item_identity = item_identity;
    state.index_identity = index_identity;
    context.scan_states.emplace(init.stateKey, std::move(state));
}

void validate_iter_next(FunctionContext& context, const LirIterNextInst& iter) {
    const std::string state_key = context.block_label + "::" + iter.itemName;
    const auto found = context.scan_states.find(state_key);
    if (found == context.scan_states.end()) {
        reject_admission(context.where() + ": iterator next for '" + iter.itemName +
            "' has no matching scan init '" + state_key + "'.");
    }
    ScanStateInfo& state = found->second;
    if (state.has_next) {
        reject_admission(context.where() + ": scan '" + state_key +
            "' has more than one iterator next.");
    }
    const IterableInfo iterable = require_iterable(context, iter.iterable, "scan iterable");
    require_scan_shape(context, iterable, iter.itemType, iter.indexName, "iterator next");
    const std::string item_identity = binding_identity(iter.itemBindingKey, iter.itemName);
    const std::string index_identity = iter.indexName.empty()
        ? std::string()
        : binding_identity(iter.indexBindingKey, iter.indexName);
    if (iterable.stripped_type != state.iterable_type ||
        normalize_direct_type(iter.itemType) != state.item_type ||
        iter.indexName != state.index_name ||
        item_identity != state.item_identity || index_identity != state.index_identity) {
        reject_admission(context.where() + ": iterator next for '" + iter.itemName +
            "' does not match its scan init.");
    }
    if (iter.bodyLabel.empty() || iter.exitLabel.empty() ||
        iter.bodyLabel == iter.exitLabel || iter.bodyLabel == context.block_label ||
        iter.exitLabel == context.block_label) {
        reject_admission(context.where() + ": scan '" + state_key +
            "' has invalid body/exit labels.");
    }
    const auto body = context.block_indices.find(iter.bodyLabel);
    if (body == context.block_indices.end() ||
        context.function.blocks[body->second].predecessors.size() != 1 ||
        context.function.blocks[body->second].predecessors.front() != context.block_label) {
        reject_admission(context.where() + ": scan body block '" + iter.bodyLabel +
            "' is not reached only from its header block.");
    }
    state.has_next = true;
    state.header_label = context.block_label;
}

void validate_index(FunctionContext& context, const LirIndexInst& index) {
    const IterableInfo object = require_iterable(context, index.object, "index object");
    if (object.kind == DirectTypeKind::Range ||
        object.kind == DirectTypeKind::Set ||
        object.kind == DirectTypeKind::Map ||
        object.kind == DirectTypeKind::Queue) {
        // Set/Map/Queue are scanned, never indexed: position is
        // insertion order for walking, not an addressing mode.
        reject_admission(context.where() + ": index object type '" + index.object.type +
            "' is not supported by the native backend yet (only Array, Vec, Span and Str).");
    }
    if (index.address) {
        // Place address of an element borrow: Str is read-only,
        // a shared ref cannot lend a mutable place, and a by-value
        // Array parameter would lend a spill copy's element. A
        // shared element borrow may also name a Vec element,
        // whose buffer address is the owner's.
        const std::string result_type = normalize_direct_type(index.type);
        const bool mutable_result = starts_with(result_type, "ref mut ");
        if (!mutable_result && !starts_with(result_type, "ref ")) {
            reject_admission(context.where() + ": index address result type '" +
                index.type + "' is not a ref view.");
        }
        if (object.kind != DirectTypeKind::Array &&
            object.kind != DirectTypeKind::Span &&
            object.kind != DirectTypeKind::Vec) {
            reject_admission(context.where() + ": index address object type '" +
                index.object.type +
                "' is not supported by the native backend yet (only Array, Span and Vec).");
        }
        // A mutable Vec element address is the field-store
        // place (`hs[0].s = ...`): the buffer header is
        // reloaded at the address instruction, bounds are
        // checked there, and the store drops/writes the
        // field in the owner's element storage, exactly like
        // a whole-element Vec store. Handing the address out
        // as a borrow binding stays forbidden in the
        // frontend (`ref mut hs[0]` is CAT0114: borrow
        // through `.span()`), so this admits no new surface
        // escape; a shared-ref object is rejected below.
        const std::string object_type = normalize_direct_type(index.object.type);
        if (mutable_result &&
            starts_with(object_type, "ref ") &&
            !starts_with(object_type, "ref mut ")) {
            reject_admission(context.where() + ": index address through shared ref '" +
                index.object.text + "' is not supported by the native backend yet.");
        }
        if (object.kind == DirectTypeKind::Array) {
            const std::string identity =
                binding_identity(index.object.bindingKey, index.object.text);
            const auto definition = lookup_definition(context, identity);
            if (!definition.has_value() ||
                (definition->kind != Definition::Kind::Object &&
                 !definition->is_address)) {
                reject_admission(context.where() + ": index address object '" +
                    index.object.text + "' does not resolve to a stack object or "
                    "address definition (a by-value copy would lose the store).");
            }
        }
    }
    if (!direct_types_compatible(index.type, object.element_type)) {
        reject_admission(context.where() + ": index result type '" + index.type +
            "' does not match element type '" + object.element_type + "'.");
    }
    require_admitted_type(context, index.type, "index result");
    validate_value(context, index.index, "USize", "index");
}

void validate_store_index(FunctionContext& context, const LirStoreIndexInst& store) {
    const IterableInfo object = require_iterable(context, store.object, "index store object");
    if (object.kind != DirectTypeKind::Array && object.kind != DirectTypeKind::Span &&
        object.kind != DirectTypeKind::Vec) {
        reject_admission(context.where() + ": index store object type '" + store.object.type +
            "' is not supported by the native backend yet (only Array, Vec and Span; Str is read-only).");
    }
    // Mutability/address, mirroring field store: a shared ref is
    // read-only, and a by-value Array parameter is a spill copy.
    // A Span value copy still points at the caller's elements, and
    // a Vec buffer copy points at the owner's heap elements, so
    // Span/Vec stores are real through any admitted definition.
    const std::string object_type = normalize_direct_type(store.object.type);
    if (object_type.rfind("ref ", 0) == 0 &&
        object_type.rfind("ref mut ", 0) != 0) {
        reject_admission(context.where() + ": index store through shared ref '" +
            store.object.text + "' is not supported by the native backend yet.");
    }
    if (object.kind == DirectTypeKind::Array) {
        const std::string identity =
            binding_identity(store.object.bindingKey, store.object.text);
        const auto definition = lookup_definition(context, identity);
        if (!definition.has_value() ||
            (definition->kind != Definition::Kind::Object &&
             definition->kind != Definition::Kind::Param &&
             !definition->is_address) ||
            (definition->kind == Definition::Kind::Param &&
             !definition->is_address &&
             object_type.rfind("ref mut ", 0) != 0)) {
            reject_admission(context.where() + ": index store object '" +
                store.object.text + "' does not resolve to a stack object or "
                "address parameter (a by-value copy would lose the store).");
        }
    }
    validate_value(context, store.index, "USize", "index store index");
    validate_value(context, store.value, object.element_type, "index store value");
}

void validate_bounds_check(FunctionContext& context, const LirBoundsCheckInst& check) {
    if (check.kind != "span" && check.kind != "replace") {
        reject_admission(context.where() + ": bounds check kind '" + check.kind +
            "' is not supported by the native backend yet.");
    }
    if (!check.receiver.has_value()) {
        reject_admission(context.where() + ": bounds check '" + check.kind +
            "' has no explicit receiver value.");
    }
    const DirectTypeInfo receiver =
        require_admitted_type(context, check.receiver->type, "bounds check receiver");
    const std::string stripped = strip_direct_ref(receiver.normalized);
    const auto receiver_info = resolve_direct_type(context.program, stripped);
    const bool receiver_ok = receiver_info.has_value() &&
        (receiver_info->kind == DirectTypeKind::Array ||
         receiver_info->kind == DirectTypeKind::Vec);
    if (!receiver_ok) {
        reject_admission(context.where() + ": bounds check '" + check.kind +
            "' receiver type '" + check.receiver->type +
            "' is not supported by the native backend yet.");
    }
    validate_value(context, *check.receiver, check.receiver->type, "bounds check receiver");
    // span carries two USize bounds; replace(index, value)
    // carries a USize index plus the new element value, validated
    // against the element type here and again at the builtin call.
    const std::size_t expected_args = 2;
    if (check.args.size() != expected_args) {
        reject_admission(context.where() + ": bounds check '" + check.kind + "' takes " +
            std::to_string(expected_args) + " arguments, got " +
            std::to_string(check.args.size()) + ".");
    }
    validate_value(context, check.args[0], "USize", "bounds check argument");
    validate_value(
        context, check.args[1],
        check.kind == "replace" ? receiver_info->element_type : std::string("USize"),
        "bounds check argument");
    const auto fail = context.block_indices.find(check.failLabel);
    if (fail == context.block_indices.end()) {
        reject_admission(context.where() + ": bounds check '" + check.kind +
            "' fail label '" + check.failLabel + "' is unknown.");
    }
    const LirBlock& fail_block = context.function.blocks[fail->second];
    const LirDefectInst* defect = fail_block.insts.empty()
        ? nullptr
        : std::get_if<LirDefectInst>(&fail_block.insts.back());
    if (defect == nullptr || defect->kind != "bounds" || fail_block.insts.size() > 2) {
        reject_admission(context.where() + ": bounds check '" + check.kind +
            "' fail block '" + check.failLabel + "' is not a bounds defect block.");
    }
}

} // namespace admission_detail

} // namespace claw::codegen::direct
