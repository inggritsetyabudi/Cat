#pragma once

#include "claw_ir/lir/lir.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace claw::codegen::direct {

// Validated view of a LirProgram inside the direct admission boundary.
// Shape/choice declarations that no admitted function references are
// collected for type resolution but never emitted on their own.
struct DirectProgram {
    // Module name -> source path, supplied by the driver so a
    // coded admission diagnostic (borrow-closure escape,
    // CAT0202) points at the right file in a multi-module
    // program. Empty for hand-built LIR; the diagnostic then
    // falls back to the driver's entry path.
    std::unordered_map<std::string, std::string> module_paths;
    std::vector<const frontend::LirFunction*> functions;
    std::vector<const frontend::LirStatic*> statics;
    const frontend::LirFunction* entry_function = nullptr;
    // Exact module-qualified symbol -> function. Same-named functions
    // in different modules coexist here; identity is the symbol.
    std::unordered_map<std::string, const frontend::LirFunction*> functions_by_symbol;
    // Bare name -> function only while unique; a duplicate bare name
    // stores nullptr so an identity-less call rejects as ambiguous
    // instead of silently picking one module's function.
    std::unordered_map<std::string, const frontend::LirFunction*> functions_by_name;
    // Same identity discipline for statics/shapes/choices: the
    // module-qualified symbol is the identity (type spellings in LIR
    // carry it, e.g. "src.left::Point"); the bare-name maps keep a
    // declaration only while unique and store nullptr once a second
    // module reuses the name, so identity-less references reject as
    // ambiguous instead of silently picking one module's declaration.
    std::unordered_map<std::string, const frontend::LirStatic*> statics_by_symbol;
    std::unordered_map<std::string, const frontend::LirStatic*> statics_by_name;
    std::unordered_map<std::string, const frontend::LirShape*> shapes_by_symbol;
    std::unordered_map<std::string, const frontend::LirShape*> shapes_by_name;
    std::unordered_map<std::string, const frontend::LirChoice*> choices_by_symbol;
    std::unordered_map<std::string, const frontend::LirChoice*> choices_by_name;
    // Safe external symbols admitted so far, linkage name -> signature,
    // so conflicting redeclarations reject during admission.
    mutable std::unordered_map<std::string, std::string> external_signatures;
};

// Throws std::runtime_error with an admission diagnostic for anything
// outside the direct admission, except the borrow-closure escape
// rejection, which is a user error and throws a coded CAT0202
// frontend::DiagnosticError with span and tutor help. Pure LIR
// validation, no LLVM types.
// require_entry is false only for `claw llvm` inspection of a
// library module without `fn main`: every function is still
// admission-validated, but no native entry wrapper is produced.
// Builds always require the entry function.
DirectProgram admit_direct_program(
    const frontend::LirProgram& program, bool require_entry = true,
    std::unordered_map<std::string, std::string> module_paths = {});

// A carried callee symbol resolves exactly by identity. Without one,
// exact unique bare name first, then unique tail segment, mirroring
// the retired text emitter; ambiguous bare names resolve to nullptr.
// A qualified base ("src.left::Point") resolves by symbol; a bare
// base resolves only while unique across the program.
const frontend::LirShape* find_direct_shape(
    const DirectProgram& program, std::string_view base);
const frontend::LirChoice* find_direct_choice(
    const DirectProgram& program, std::string_view base);
// A static reference is always to the referencing function's own
// module (statics are not shared); resolve module::name first, then
// a unique bare name for hand-built LIR without module context.
const frontend::LirStatic* find_direct_static(
    const DirectProgram& program, std::string_view module_name,
    std::string_view name);

const frontend::LirFunction* resolve_direct_callee(
    const DirectProgram& program, std::string_view callee,
    std::string_view callee_symbol = {});

// Canonical type spelling: trimmed, generic arguments rejoined with ", ",
// "ref Str" folded to "Str" (the canonical LIR spelling of a Str view),
// scoped ref[s] folded to plain ref, and a view shape's scope argument
// canonicalized to "borrow" (scope names are checker facts, not ABI).
// Scoped ref mut[...] stays explicit so admission rejects it by name.
std::string normalize_direct_type(std::string_view type_text);
bool is_direct_ref_type(std::string_view normalized_type);
std::string strip_direct_ref(std::string_view normalized_type);
// Ref-ness may differ between a declared value type and the context type:
// the emitter materializes the declared form and both share the stripped
// LLVM value type. Everything else must match exactly after normalization.
bool direct_types_compatible(std::string_view declared, std::string_view expected);

enum class DirectTypeKind {
    Unit,
    Bool,
    Integer,
    Float,
    Str,
    String,
    Anchor,
    Arena,
    Pool,
    Id,
    Tuple,
    Shape,
    Choice,
    Range,
    Array,
    Span,
    Vec,
    // Set/Map: owned hashed header {ptr, live, cap, used,
    // first_live} over dense berlubang slots (i48); Set[T]
    // stores T elements, Map[K, V] stores Tuple[K, V] pairs.
    // Queue[T]: owned heap buffer {ptr, len, cap, head}
    // (i50 head offset, live range [head, head + len)).
    // All in insertion order.
    Set,
    Map,
    Queue,
    Ref,
    // Closure value `fn(A) -> R`: fat pointer {code, env}.
    Fn,
};

struct DirectFieldInfo {
    std::string name;
    std::string type; // normalized
    std::size_t offset_bytes = 0;
    std::size_t size_bytes = 0;
    std::size_t align_bytes = 1;
};

struct DirectCaseInfo {
    std::string name;
    std::vector<std::string> payload_types; // normalized
    // Payload field offsets are relative to the payload start.
    std::vector<DirectFieldInfo> payload_fields;
};

// Fully resolved admitted type: layout, fields/cases and owned-drop
// behaviour, mirroring the text emitter's abiLayoutForType /
// resolveShapeLayout / resolveChoiceType / typeHasOwnedDrop.
struct DirectTypeInfo {
    std::string normalized;
    DirectTypeKind kind = DirectTypeKind::Unit;
    std::size_t size_bytes = 0;
    std::size_t align_bytes = 1;
    // Anchor/Arena/Pool payload, Range/Array/Span/Vec/Set/Queue
    // element, Map stored pair (`Tuple[K, V]`), or Ref inner type.
    std::string element_type;
    // Map only: the pair's key and value types, normalized.
    std::string key_type;
    std::string value_type;
    std::size_t array_length = 0; // Array element count / Pool capacity
    std::vector<DirectFieldInfo> fields; // Tuple and Shape
    std::vector<DirectCaseInfo> cases;   // Choice
    std::size_t tag_size_bytes = 4;      // Choice
    std::size_t payload_offset_bytes = 0;
    std::size_t payload_size_bytes = 0;
    // Non-generic shape/choice LLVM named-struct symbol; empty otherwise.
    std::string named_struct;
    bool owned_drop = false;
    // Fn only: parameter types and return type, normalized.
    std::vector<std::string> fn_param_types;
    std::string fn_return_type;
};

// Parsed `fn(A, B) -> R` spelling; std::nullopt when the text is
// not a function type. Parameter/return texts are normalized.
struct DirectFnType {
    std::vector<std::string> param_types;
    std::string return_type;
};
std::optional<DirectFnType> parse_direct_fn_type(std::string_view type_text);

// std::nullopt means the type is outside the direct admission.
std::optional<DirectTypeInfo> resolve_direct_type(
    const DirectProgram& program, std::string_view type_text);
bool is_admitted_direct_type(const DirectProgram& program, std::string_view type_text);

// `ref mut` over a scalar (Bool/Integer/Float): the view must carry
// the owner's address so assignment writes through; a by-value copy
// would silently lose the store.
bool is_direct_ref_mut_scalar_type(
    const DirectProgram& program, std::string_view type_text);
// Pointer ABI for a parameter: indirect always; borrow only for
// shape/choice aggregates and ref mut scalars. Other borrowed values
// pass by value. Admission and builder share this one definition.
bool direct_param_is_address(
    const DirectProgram& program, const frontend::LirParam& param);
// The pass kind a type spelling carries at a function boundary,
// derived from the type alone: the frontend layout classification
// (types_layout.cpp classifyAggregatePass) mirrored over the
// resolved direct type. The uniform closure ABI is derived from
// the `fn(A) -> R` spelling through this one definition, so a
// closure call site, its thunk, and the outlined body agree with
// the named-function ABI for every admitted signature type.
// Unknown when the type does not resolve natively.
frontend::AbiPassKind direct_type_pass_kind(
    const DirectProgram& program, std::string_view type_text);
// A returned `ref Array[T, N]` / `ref mut Pool[T, N]` carries
// the owner's address, like a `ref Array` parameter: both are
// inline storage, so an aggregate copy would detach the view
// from the owner (and share owned elements with it).
// Admission and builder share this one definition for the
// pointer return ABI.
bool direct_ref_inline_is_address(
    const DirectProgram& program, std::string_view type_text);

// Zero-size stored types (ratified design decision, 2026-12-25): Unit, an empty
// shape, a shape whose fields are all zero-size, and a generic
// instantiation of those have size 0 and alignment 1 and are
// legal elements/payloads of every container (Vec, Array, Span,
// Set, Map, Queue, Arena, Pool) and generic instantiation. The
// initial representation is an internal one-byte dummy slot:
// the dummy byte is never read or written as a value (loads and
// stores of the value access 0 bytes, hash/equality never touch
// the slot, drop is a no-op), unique element addresses are not
// a language promise, and the stride is not a layout/ABI the
// surface can observe, so a count-only no-allocation
// representation may replace it later without changing
// semantics. This predicate plus direct_slot_stride below are
// the single source of truth every container shares (the
// frontend layout mirror is storedSlotStrideBytes for the
// inline Array/Pool layouts); no container keeps its own
// stride branch.
inline bool direct_is_zero_size(const DirectTypeInfo& info) {
    return info.size_bytes == 0;
}

// Slot stride of a stored element/payload: max(size, 1), so a
// zero-size element occupies the one-byte dummy slot above and
// every other admitted type (size % align == 0) strides by its
// size. Admission, builder, drop glue, scan, and the Arena
// runtime stride argument all take this one definition.
inline std::size_t direct_slot_stride(const DirectTypeInfo& info) {
    return direct_is_zero_size(info) ? std::size_t{1} : info.size_bytes;
}

// Set/Map slot layout (2026-12-24, hybrid index i46; dense
// berlubang i48): the element/pair sits at offset 0 exactly
// as in a Vec slot, in first-insertion order, and the key's
// UInt64 hash -- computed once from the incoming key at
// insertion, sign bit forced -- is stored in the trailing
// eight bytes, so search filters on the stored hash and
// never recomputes a stored key's hash (a hand-written Hash
// runs once per operation, on the probe or incoming key
// only). The forced sign bit doubles as the live marker: a
// removed slot is a hole whose trailing hash is 0, and scan
// and drop glue skip holes (runtime_smq.cpp owns the header
// {ptr, live, cap, used, first_live}, the holes > live
// compaction threshold, and the amortized argument). Behind
// the dense slots, in the same allocation, the runtime
// keeps an open-addressing index of 2*cap tagged entries
// naming live dense indices; scan, drop glue, and iteration
// read only the dense slots, so insertion order and reverse
// live-order drop are untouched by the index. The hash
// offset rounds the element size up to eight; the stride
// rounds offset + 8 up to the slot alignment (at least
// eight), so every slot keeps the element alignment and the
// hash stays eight-aligned. Queue slots keep the plain
// direct_slot_stride: no key, no hash, no index. Admission,
// builder, drop glue, and scan share these three definitions.
inline std::size_t direct_hash_slot_align(const DirectTypeInfo& info) {
    return info.align_bytes < 8 ? std::size_t{8} : info.align_bytes;
}
inline std::size_t direct_hash_slot_offset(const DirectTypeInfo& info) {
    const std::size_t size = direct_slot_stride(info);
    return (size + 7) & ~std::size_t{7};
}
inline std::size_t direct_hash_slot_stride(const DirectTypeInfo& info) {
    const std::size_t align = direct_hash_slot_align(info);
    const std::size_t end = direct_hash_slot_offset(info) + 8;
    return (end + align - 1) & ~(align - 1);
}

// Native `Default.default()` surface (PRD section 22 point 3):
// builtin scalar/text/Unit, containers (empty Vec, elementwise
// Array, `None` Maybe, elementwise tuple), `@derive(Default)`
// shapes field-by-field (generic shapes at their concrete type
// arguments), and hand-written `implements ... with Default`
// types dispatched to their method (generic impls at concrete
// arguments) from a derived field, a container element, or a
// `T: Default` bound instantiation. Set/Map/Queue default to
// the empty container unconditionally: no element/key/value
// is constructed, so none needs a Default of its own.
// Derived choices (which variant is the default
// is not decided) are rejected by design; view,
// Id/Arena/Pool/Anchor/closure, and uninstantiated
// generic-parameter Default stay staged by name. Admission
// and builder share this one definition so they cannot
// diverge.
bool direct_default_supported(
    const DirectProgram& program, std::string_view type_text);
// The hand-written `Default.default` method for one concrete
// type, or nullptr when the type's Default is builtin/derived/
// absent (or, defensively, ambiguous). Identity is the return
// type text: module-qualified, so same-named types in other
// modules never match. Admission and builder share this one
// definition.
const frontend::LirFunction* direct_handwritten_default(
    const DirectProgram& program, std::string_view type_text);

// Native `Show.show()` / f-string surface (PRD section 22 point
// 3, format decided 2026-12-23): builtin scalar/text/Unit plus
// `@derive(Show)` shapes and choices rendered in construction
// form (`Point { x: 1, y: 2 }`, `ok(1)`, `none`), recursing
// through each field/payload's own Show. Nested derived types,
// generic types at concrete arguments, tuples, the builtin
// `Maybe`/`Result`/`ArenaError` choices, containers
// (`Vec`/`Array`/`Span` as the collection literal
// `[element, ...]`, `Range` as `start..end` / `start..=end`),
// and hand-written `implements ... with Show` types (dispatch
// to the method, generic impls at concrete arguments) recurse
// the same way. `Set`/`Map`/`Queue`, view, `Id`/`Arena`/`Pool`/
// `Anchor`/closure, and uninstantiated generic-parameter forms
// stay staged by name. Admission and builder share this one
// definition; the blocker names the innermost unsupported type
// for the tutor diagnostic (empty when supported).
bool direct_show_supported(
    const DirectProgram& program, std::string_view type_text);
std::string direct_show_blocker(
    const DirectProgram& program, std::string_view type_text);
// The hand-written `Show.show` method for one concrete type, or
// nullptr when the type's Show is builtin/derived/absent (or,
// defensively, ambiguous). Identity is the receiver type text:
// module-qualified, so same-named types in other modules never
// match. Admission and builder share this one definition.
const frontend::LirFunction* direct_handwritten_show(
    const DirectProgram& program, std::string_view type_text);

// The builtin `Drop.drop` method for one concrete shape type,
// or nullptr when the shape does not implement `Drop` (or,
// defensively, ambiguously). Identity is the receiver type
// text plus the `builtin::Drop` contract identity, so a
// same-spelled user contract never dispatches. Admission
// (owned_drop) and the builder (the call before the fields
// drop) share this one definition; a generic impl reaches
// here as its concrete monomorphized copy.
const frontend::LirFunction* direct_drop_method(
    const DirectProgram& program, std::string_view type_text);

// Native `Hash.hash() -> UInt64` / `Equal.equal(ref Self) ->
// Bool` surface (Set/Map key contract): builtin integers,
// Bool, Char, USize, Str and String hash/compare structurally
// (text by exact bytes) and Unit hashes to one fixed constant
// with equality always true (no element memory is read); an `@derive(Hash)` / `@derive(Equal)`
// shape recurses field by field in declaration order; a
// hand-written `implements ... with Hash` / `with Equal` type
// dispatches to its method (generic impls at concrete
// arguments) and wins over the derived/builtin form. Every
// other type (floats, choices without a hand-written impl,
// containers, tuples, view, Id/Arena/Pool/Anchor/closure, an
// uninstantiated generic parameter) stays staged by name.
// Admission and builder share these definitions; the blocker
// names the innermost unsupported type (empty when supported).
bool direct_hash_supported(
    const DirectProgram& program, std::string_view type_text);
bool direct_equal_supported(
    const DirectProgram& program, std::string_view type_text);
std::string direct_hash_blocker(
    const DirectProgram& program, std::string_view type_text);
std::string direct_equal_blocker(
    const DirectProgram& program, std::string_view type_text);
// The hand-written `Hash.hash` / `Equal.equal` method for one
// concrete type, or nullptr when the type's contract is
// builtin/derived/absent (or, defensively, ambiguous).
// Identity is the receiver type text, exactly like
// direct_handwritten_show.
const frontend::LirFunction* direct_handwritten_hash(
    const DirectProgram& program, std::string_view type_text);
const frontend::LirFunction* direct_handwritten_equal(
    const DirectProgram& program, std::string_view type_text);

bool is_signed_direct_integer_type(std::string_view normalized_type);
bool is_unsigned_direct_integer_type(std::string_view normalized_type);
bool is_direct_integer_type(std::string_view normalized_type);
// Collection elements (Array/Vec/Span) admit any natively
// resolved element, drop types included; element size/align come
// from resolve_direct_type, never a side table.
bool is_direct_floating_type(std::string_view normalized_type);
unsigned direct_integer_bit_width(std::string_view normalized_type);

std::string binding_identity(std::string_view binding_key, std::string_view name);

bool is_integer_literal_text(std::string_view text);
bool is_string_literal_text(std::string_view text);
std::optional<std::string> decode_string_literal_text(std::string_view text);

struct IntegerLiteralValue {
    bool negative = false;
    // Normalized decimal magnitude, exactly as the text emitter prints it.
    std::string magnitude;
};
std::optional<IntegerLiteralValue> parse_integer_literal_value(std::string_view text);
bool integer_literal_fits_type(
    const IntegerLiteralValue& value, std::string_view normalized_type);
bool is_float_literal_text(std::string_view text);
// IEEE bits plus bit width (32 for Float32, 64 for Float64).
std::optional<std::pair<std::uint64_t, unsigned>> float_literal_bits(
    std::string_view text, std::string_view normalized_type);

} // namespace claw::codegen::direct
