#pragma once

// Internal builder state shared by builder*.cpp. Admission has already
// validated the program; the builder mirrors the text emitter's value /
// address state machine exactly, including cleanup order.
#include "claw_backend/codegen/direct/admission.h"
#include "claw_backend/codegen/direct/builder.h"

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/NoFolder.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace llvm {
class BasicBlock;
class Function;
class GlobalVariable;
class StructType;
class Type;
class Value;
} // namespace llvm

namespace claw::codegen::direct {

using namespace claw::frontend;

struct ModuleBuilder {
    const DirectProgram& program;
    // Release profile: Arena get/get_mut keep only the bounds check;
    // debug also checks the id tag and generation and panics.
    bool release = false;
    llvm::LLVMContext& context;
    std::unique_ptr<llvm::Module> module;
    llvm::StructType* slice_type = nullptr;
    llvm::StructType* buffer_type = nullptr;
    // Set/Map hashed header {ptr, live, cap, used, first_live}
    // (dense berlubang, i48; runtime_smq.cpp owns the layout).
    llvm::StructType* hashed_buffer_type = nullptr;
    // Queue header {ptr, len, cap, head} (i50): live
    // elements are [head, head + len); pop advances head.
    llvm::StructType* queue_buffer_type = nullptr;
    std::unordered_map<std::string, llvm::Function*> functions_by_symbol;
    std::unordered_map<std::string, llvm::GlobalVariable*> statics_by_symbol;
    // One atomic taken-flag per static Pool, keyed by the static's
    // symbol: take() exchanges it exactly once per program.
    std::unordered_map<std::string, llvm::GlobalVariable*> static_taken_by_symbol;
    std::unordered_map<std::string, llvm::GlobalVariable*> string_globals_by_key;
    std::unordered_map<std::string, llvm::Function*> runtime_functions_by_symbol;
    std::unordered_map<std::string, llvm::Type*> llvm_types_by_name;
    std::unordered_map<std::string, llvm::StructType*> named_structs_by_symbol;
    // Outlined owned-drop glue, keyed by payload/element type
    // text. Arena, Anchor and Vec are the heap indirections a
    // recursive owned type can cycle through (Node { children:
    // Arena[Node] }, Node { kids: Vec[Node] }), so their drop is a
    // real function call, never inline expansion: recursion depth
    // follows the data, not the type.
    enum class DropGlueKind { Arena, Anchor, Vec, HashedBuffer, Queue };
    std::unordered_map<std::string, llvm::Function*> arena_drop_functions;
    std::unordered_map<std::string, llvm::Function*> anchor_drop_functions;
    std::unordered_map<std::string, llvm::Function*> vec_drop_functions;
    // Set/Map buffers: reverse live-order element drop over
    // the dense berlubang insertion-order slots (holes
    // skipped, i48), slots carry the trailing stored hash /
    // hole marker, so the stride is direct_hash_slot_stride,
    // not the element stride. The hybrid index behind the
    // dense slots holds no owned values and is freed with the
    // one allocation.
    std::unordered_map<std::string, llvm::Function*> hashed_drop_functions;
    // Queue buffers (i50): reverse live-order element drop
    // over [head, head + len) at the plain element stride.
    std::unordered_map<std::string, llvm::Function*> queue_drop_functions;
    std::vector<std::pair<DropGlueKind, std::string>> drop_function_queue;

    // Outlined derived-Show glue, keyed by type text: one
    // `buffer(ptr)` function per `@derive(Show)` shape/choice,
    // tuple, and builtin Maybe/Result instantiation rendered,
    // so nested rendering is a call, not inline expansion.
    std::unordered_map<std::string, llvm::Function*> show_functions;
    std::vector<std::string> show_function_queue;
    llvm::Function* show_function(std::string_view type_text);
    void build_show_functions();

    // One outlined closure body: capture environment layout plus
    // the uniform-ABI thunk stored as the closure value's code
    // pointer and the environment drop function stored in the
    // environment header of a heap (move) environment. A borrow
    // environment carries a null drop header, so dropping a
    // closure value never frees the creator's stack environment.
    struct ClosureEnvInfo {
        struct Capture {
            std::string type; // capture type, ref stripped
            // The outlined capture parameter's ABI: address
            // parameters receive the environment slot itself
            // (a mutated `move` capture, whose assignment must
            // persist in the slot; a borrowed aggregate whose
            // identity is the owner's storage), by-value
            // parameters receive a load of the slot (a borrow
            // capture of a carrier/`Str` view copies the viewed
            // bits, exactly like a named `ref` parameter).
            bool pass_address = false;
            // False only for a static capture: the environment
            // slot holds a copy of the static's bits (a static
            // Pool claimed through take() inside the body), and
            // dropping that copy would drop payloads the static
            // still owns. The static itself is never dropped.
            bool drop_owned = true;
            std::size_t offset_bytes = 0;
        };
        std::vector<Capture> captures;
        std::vector<std::string> fn_param_types;
        // Uniform closure ABI mirrors the named-fn ABI of the
        // outlined body: an indirect parameter (owned
        // aggregate over the direct threshold, a borrowed
        // container/shape place) travels by address, and an
        // indirect return travels through a caller slot
        // after the environment pointer. Without this, an
        // owned signature (`fn(String) -> String`) thunk
        // passed the buffer header by value to an outlined
        // body declared with a slot and an address parameter.
        std::string fn_return_type;
        std::size_t env_size_bytes = 8;
        std::size_t env_align_bytes = 8;
        llvm::Function* thunk = nullptr;
        llvm::Function* drop_function = nullptr;
    };
    std::unordered_map<std::string, ClosureEnvInfo> closures_by_symbol;
    // Scan admitted Closure.create* calls, lay out environments,
    // and declare thunk/drop functions before user function bodies.
    void prepare_closures();
    // Define thunk/drop bodies after user function bodies.
    void build_closure_functions();
    ModuleBuilder(const DirectProgram& program_, llvm::LLVMContext& context_)
        : program(program_), context(context_) {}

    // A static reference names the referencing function's own module
    // static; resolve by module-qualified symbol, never bare name.
    llvm::GlobalVariable* static_global(
        std::string_view module_name, std::string_view name) const {
        if (!module_name.empty()) {
            const std::string symbol =
                std::string(module_name) + "::" + std::string(name);
            if (const auto found = statics_by_symbol.find(symbol);
                found != statics_by_symbol.end()) {
                return found->second;
            }
        }
        const LirStatic* decl = find_direct_static(program, module_name, name);
        if (decl != nullptr) {
            const auto found = statics_by_symbol.find(decl->link.symbol);
            if (found != statics_by_symbol.end()) {
                return found->second;
            }
        }
        return nullptr;
    }

    DirectTypeInfo type_info(std::string_view normalized_type);
    // Value representation: ref T is a pointer, aggregates are structs.
    llvm::Type* llvm_type(std::string_view normalized_type);
    // Stripped value type used for parameters, returns, loads and stores.
    llvm::Type* abi_type(std::string_view normalized_type);
    // Storage-slot type for an element/payload: Unit is a one-byte
    // dummy slot, everything else is its value ABI type.
    llvm::Type* slot_abi_type(std::string_view normalized_type);

    llvm::GlobalVariable* intern_string(const std::string& key, const std::string& bytes);
    llvm::Function* runtime_function(
        const std::string& symbol, llvm::Type* return_type,
        const std::vector<llvm::Type*>& param_types);
    llvm::Function* runtime_print_function(
        std::string_view callee, std::string_view effective_type);
    llvm::Function* division_by_zero_function();
    llvm::Function* shift_out_of_range_function();
    llvm::Function* integer_overflow_function();
    // Bounds defects (named like overflow, with the offending
    // index/range and length): declared once per symbol, all
    // noreturn void(i64...) runtime functions.
    llvm::Function* bounds_defect_function(const char* symbol, std::size_t i64_params);
    llvm::Function* index_out_of_bounds_function();
    llvm::Function* span_out_of_bounds_function();
    llvm::Function* str_range_out_of_bounds_function();
    llvm::Function* generic_bounds_defect_function();
    llvm::Function* unreachable_choice_function();
    llvm::Function* str_eq_function();
    // Declare (once) the outlined drop function for an Arena[T] /
    // Anchor[T] payload type or a Vec[T] element type and queue
    // its body for generation after the user functions. The Vec
    // glue takes the address of the buffer header.
    llvm::Function* arena_drop_function(std::string_view payload_type);
    llvm::Function* anchor_drop_function(std::string_view payload_type);
    llvm::Function* vec_drop_function(std::string_view element_type);
    llvm::Function* hashed_drop_function(std::string_view element_type);
    llvm::Function* queue_drop_function(std::string_view element_type);
    void build_drop_functions();
};

// Integer overflow contract (PRD section 22 point 13): ordinary
// operators are Checked in every mode (out of range is a defect);
// the explicit builtin families wrap, saturate, or report overflow
// as a flag the caller turns into Maybe[T] (Maybe mode).
enum class IntegerOverflowMode {
    Checked,
    Wrapping,
    Saturating,
    Maybe,
};

struct IntegerArithmeticResult {
    llvm::Value* value = nullptr;
    // Set only in Maybe mode: true when the exact result is out of
    // range (or, for div/rem, the divisor is zero).
    llvm::Value* overflow = nullptr;
};

// One byte range of Show text being assembled (builder_show.cpp).
// `owned` is a nested Show result buffer freed after the
// assembly copies its bytes; borrowed ranges own nothing here.
struct ShowTextPart {
    llvm::Value* data = nullptr;
    llvm::Value* length = nullptr;
    llvm::Value* owned = nullptr;
};

// Growable Show text buffer (builder_show.cpp) for a container
// whose element count is only known at runtime: one owned
// allocation that doubles as parts append, freed by nobody --
// it becomes the result String. Slots live in the entry block
// so the element loop can update them.
struct ShowBufferState {
    llvm::Value* data_slot = nullptr;
    llvm::Value* length_slot = nullptr;
    llvm::Value* capacity_slot = nullptr;
};

struct PendingIterBinding {
    LirValue iterable;
    std::string item_name;
    std::string index_name;
    std::string item_type;
    std::string state_key;
    std::string item_binding_key;
    std::string index_binding_key;
};

// Iterator slots mirroring the text emitter's IteratorState.
struct IteratorState {
    llvm::Value* index_slot = nullptr;
    llvm::Value* item_slot = nullptr;
    llvm::Value* range_current_slot = nullptr;
    llvm::Value* range_end_slot = nullptr;
    llvm::Value* range_inclusive_slot = nullptr;
    llvm::Value* range_finished_slot = nullptr;
    llvm::Value* visible_index_slot = nullptr;
    std::size_t item_align = 1;
    bool is_range = false;
};

struct PendingBinding {
    LirValue source;
    std::string variant_name;
    std::vector<std::string> binding_names;
    std::vector<std::string> binding_keys;
    // Aligned with binding_names: a `ref payload` view into a
    // borrowed scrutinee's storage (address, never a copy).
    std::vector<bool> binding_borrowed;
};

// Pointer ABI mirrors the emitter; one shared definition with admission.
inline bool param_is_address(const DirectProgram& program, const LirParam& param) {
    return direct_param_is_address(program, param);
}

inline bool is_borrow_pointer_object_type(
    const DirectProgram&, std::string_view normalized_type) {
    // Every local borrow object stores the owner's address. The old
    // by-value copy representation lost mutation through a local
    // `ref mut` shape/choice binding (maturity K14) and made the
    // borrow's identity a copy for every other inner type as well.
    return is_direct_ref_type(normalized_type);
}

struct FunctionBuilder {
    ModuleBuilder& module_builder;
    const LirFunction& function;
    llvm::Function* llvm_function = nullptr;
    // NoFolder: keep instructions parallel to the text emitter.
    llvm::IRBuilder<llvm::NoFolder> builder;
    std::unordered_map<std::string, llvm::BasicBlock*> blocks_by_label;
    std::unordered_map<std::string, llvm::Value*> stack_slots_by_identity;
    // Local borrow objects store the owner's address (a ptr slot),
    // not a copy of the value: mutation through `ref mut` must reach
    // the owner (maturity K14).
    std::unordered_set<std::string> borrow_pointer_objects;
    std::unordered_map<std::string, std::string> object_types_by_identity;
    std::unordered_map<std::string, llvm::Value*> values_by_identity;
    std::unordered_map<std::string, llvm::Value*> addresses_by_identity;
    // Spill addresses are path-sensitive: a spill store executes in one
    // block, so the cached address is only reusable from that same block.
    // Keyed by the SSA value being spilled (redefinition = new SSA).
    std::unordered_map<llvm::Value*, std::pair<llvm::BasicBlock*, llvm::Value*>>
        spill_addresses_by_value;
    std::unordered_set<std::string> allocated_local_names;
    std::unordered_map<std::string, std::vector<PendingBinding>> pending_bindings;
    std::unordered_map<std::string, std::vector<PendingIterBinding>> pending_iter_bindings;
    std::unordered_map<std::string, IteratorState> iterator_states;
    std::unordered_set<std::string> uninitialized_owned_aggregates;
    // Hidden drop flags (definite assignment, ratified design decision 2026-12-22):
    // one Bool slot per owned binding that reaches a conditional
    // drop, set when a value is stored, cleared when it moves
    // out or drops. Definite bindings have no flag.
    std::unordered_map<std::string, llvm::Value*> drop_flags_by_identity;
    std::unordered_map<std::string, std::unordered_set<std::string>> initialized_fields;
    // Bounds-check fail label -> the named defect call (function
    // plus the already-materialized index/range and length
    // values) that the LIR defect block emits. The check block
    // dominates its defect block, so the SSA values stay valid;
    // a defect block built without a stash falls back to the
    // generic named bounds defect.
    struct PendingDefectCall {
        llvm::Function* function = nullptr;
        std::vector<llvm::Value*> args;
    };
    std::unordered_map<std::string, PendingDefectCall> defect_calls_by_label;
    llvm::Value* return_slot = nullptr;
    llvm::BasicBlock* next_original_block = nullptr;
    int next_local = 0;
    int next_inline_block = 0;

    FunctionBuilder(ModuleBuilder& owner, const LirFunction& fn)
        : module_builder(owner), function(fn), builder(owner.context) {}

    std::string temp_name(std::string_view prefix);
    llvm::BasicBlock* inline_block(std::string_view prefix);
    llvm::Type* llvm_type(std::string_view normalized_type) {
        return module_builder.llvm_type(normalized_type);
    }
    llvm::Type* abi_type(std::string_view normalized_type) {
        return module_builder.abi_type(normalized_type);
    }
    // LLVM type of one storage slot for an element/payload type:
    // a zero-size type's slot is the one-byte dummy
    // (direct_slot_stride, addressing only), every other type
    // uses its value ABI type.
    llvm::Type* slot_abi_type(std::string_view normalized_type) {
        return module_builder.slot_abi_type(normalized_type);
    }
    DirectTypeInfo type_info(std::string_view normalized_type) {
        return module_builder.type_info(normalized_type);
    }

    llvm::Value* create_entry_alloca(
        llvm::Type* type, std::size_t align_bytes, const std::string& name);
    llvm::Value* load_from(
        llvm::Value* address, std::string_view type_text, const std::string& name);
    llvm::Value* load_from_align(
        llvm::Value* address, std::string_view type_text, std::size_t align_bytes,
        const std::string& name);
    void store_to(llvm::Value* address, std::string_view type_text, llvm::Value* value);
    void store_to_align(
        llvm::Value* address, std::string_view type_text, std::size_t align_bytes,
        llvm::Value* value);
    llvm::Value* materialize_string_slice(const LirValue& value);
    llvm::Value* materialize_value(const LirValue& value, std::string_view effective_type);
    // Literals adapt to the context type; named values materialize in
    // their declared form, exactly like the emitter's ensureValue.
    llvm::Value* materialize_for(const LirValue& value, std::string_view context_type);
    llvm::Value* materialize_address(const LirValue& value, std::string_view declared_type);
    std::string effective_value_type(const LirValue& value);

    // Branch to a noreturn defect call when condition holds; the
    // insert point ends in the surviving block.
    void emit_defect_branch(
        llvm::Value* condition, llvm::Function* defect, std::string_view prefix);
    // Call a noreturn runtime defect function with i64 arguments
    // and terminate the block with unreachable.
    void emit_defect_call(
        llvm::Function* defect, const std::vector<llvm::Value*>& args);
    // add/sub/mul/div/rem over a signed/unsigned integer type under
    // the overflow contract. Div/rem by zero defects except in
    // Maybe mode, where it sets the overflow flag instead.
    IntegerArithmeticResult emit_integer_arithmetic(
        std::string_view op, std::string_view type_text, llvm::Value* left,
        llvm::Value* right, IntegerOverflowMode mode, const std::string& result_name);
    IntegerArithmeticResult emit_integer_negation(
        std::string_view type_text, llvm::Value* operand, IntegerOverflowMode mode,
        const std::string& result_name);

    void build_call(const LirCallInst& call);
    void build_binary(const LirBinaryInst& binary);
    void build_builtin(const LirCallInst& call);
    // Store the Default value of an admitted type (see
    // direct_default_supported) into `address`: zero scalars/text,
    // empty Vec, elementwise Array, None Maybe,
    // `@derive(Default)` shapes field-by-field, and hand-written
    // `implements ... with Default` types by dispatching to
    // their method. Owned fields are constructed exactly once;
    // the caller owns the result and drops it exactly once.
    void emit_default_into(llvm::Value* address, std::string_view type_text);
    // FString.format expansion over the native Show surface
    // (builder_fstring.cpp).
    void build_fstring(const LirCallInst& call);
    // Show rendering (builder_show.cpp): assemble parts into one
    // owned String, freeing owned temporary buffers after the
    // copy; append one value's Show text as parts; render one
    // aggregate value through its outlined Show function; a
    // hand-written Show type dispatches to its method instead.
    llvm::Value* assemble_show_string(const std::vector<ShowTextPart>& parts);
    void append_show_literal(
        std::vector<ShowTextPart>& parts, const std::string& text);
    void append_show_part(
        std::vector<ShowTextPart>& parts, llvm::Value* address,
        std::string_view type_text);
    llvm::Value* emit_show_string(
        llvm::Value* address, std::string_view type_text);
    // Call the hand-written `Show.show` method for `type_text`
    // on the borrowed value at `address`; admission proved it
    // exists (direct_handwritten_show). Returns the owned
    // String the method returns.
    llvm::Value* emit_handwritten_show(
        llvm::Value* address, std::string_view type_text);
    // Growable buffer for container Show: init, append one byte
    // range / literal / value's Show text, finish as a String.
    ShowBufferState emit_show_buffer_init();
    void emit_show_buffer_append(
        const ShowBufferState& state, llvm::Value* data,
        llvm::Value* length);
    void emit_show_buffer_append_literal(
        const ShowBufferState& state, const std::string& text);
    void emit_show_buffer_append_part(
        const ShowBufferState& state, llvm::Value* address,
        std::string_view type_text);
    llvm::Value* emit_show_buffer_finish(const ShowBufferState& state);
    // The outlined Show function body for one aggregate or
    // container type: construction form, field/payload/element
    // recursion.
    llvm::Value* emit_show_body(
        llvm::Value* address, std::string_view type_text);
    void build_closure_builtin(const LirCallInst& call, const std::string& tag);
    // Set/Map/Queue buffer containers plus the Hash/Equal key
    // contract (builder_smq.cpp): insertion-order storage in
    // the Vec header, hash-filtered search where equality
    // decides, duplicates dropped exactly once, removal
    // shifting later elements down without a double drop.
    void build_smq_builtin(const LirCallInst& call, const std::string& tag);
    // Hash of the value at `address` (admission proved
    // direct_hash_supported): builtin structural, derived
    // shape fieldwise, hand-written dispatch. Borrows only;
    // drops nothing.
    llvm::Value* emit_hash_value(
        llvm::Value* address, std::string_view type_text);
    // Equality of the two borrowed values at the addresses
    // (admission proved direct_equal_supported). Borrows only;
    // drops nothing.
    llvm::Value* emit_equal_values(
        llvm::Value* left_address, llvm::Value* right_address,
        std::string_view type_text);
    // Drop a closure value at `address`: call the environment
    // header's drop function when present, no-op otherwise.
    void emit_closure_drop(std::string_view type_text, llvm::Value* address);
    void build_external_call(const LirCallInst& call);

    llvm::Value* field_address(const LirValue& object, std::string_view field);
    void build_field(const LirFieldInst& field);
    void build_store_field(const LirStoreFieldInst& store);
    void construct_choice(
        llvm::Value* address, std::string_view type_text, std::string_view variant_name,
        const std::vector<LirValue>& payloads);
    void build_choice_make(const LirChoiceMakeInst& make);
    void materialize_binding(const PendingBinding& binding);
    void build_switch(const LirSwitchInst& switch_inst);
    // Returns true when try terminated the block (success label present).
    bool build_try(const LirTryInst& try_inst);
    void emit_owned_drop(std::string_view type_text, llvm::Value* address);
    // Drop every live arena payload in reverse allocation order
    // (a call to the outlined glue for this payload type).
    void emit_arena_drop_payloads(llvm::Value* handle, std::string_view payload_type);
    // Drop every live Pool[T, N] payload in reverse allocation
    // order. Inline expansion is finite: a payload cycle through
    // Pool has no finite layout, so nesting depth follows the type.
    // The address points at the inline pool storage.
    void emit_pool_drop_payloads(llvm::Value* address, std::string_view pool_type);
    // The reverse-order loop itself; only the outlined glue body
    // calls this, so a payload containing its own Arena[T] recurses
    // through the function boundary.
    void emit_arena_drop_payloads_loop(llvm::Value* handle, std::string_view payload_type);
    // The Vec reverse-order element drop loop plus buffer free;
    // only the outlined glue body calls this, so an element
    // containing its own Vec[T] recurses through the function
    // boundary. The address points at the buffer header.
    void emit_vec_drop_loop(
        llvm::Value* address, std::string_view element_type,
        bool hashed_slots = false, bool queue_slots = false);
    // Drop the live elements in [floor, count) of a collection
    // buffer exactly once in reverse order, skipping Set/Map
    // holes when hashed_slots; the buffer itself is kept
    // (clear/truncate, D5). The caller publishes the new
    // length before calling, so Drop code observes the
    // post-operation container.
    void emit_collection_drop_range(
        llvm::Value* data, llvm::Value* floor, llvm::Value* count,
        std::string_view element_type, bool hashed_slots);
    void build_drop(const LirDropInst& drop);
    void set_drop_flag(const std::string& identity, bool value);
    void build_str_range_view(const LirStrRangeViewInst& view);
    IteratorState& ensure_iterator_state(
        std::string_view state_key, std::string_view item_name,
        std::string_view index_name, std::string_view item_type, bool is_range);
    void materialize_iter_binding(const PendingIterBinding& binding);
    void build_scan_init(const LirScanInitInst& init);
    void build_iter_next(const LirIterNextInst& iter, std::string_view header_label);
    llvm::Value* index_address(
        const LirValue& object, const LirValue& index, std::string_view element_type);
    void build_index(const LirIndexInst& index);
    void build_store_index(const LirStoreIndexInst& store);
    void build_bounds_check(const LirBoundsCheckInst& check);
    DirectFieldInfo field_info_for(const DirectTypeInfo& aggregate, std::string_view field);

    void build();
};

std::string sanitize_local_name(std::string_view name);
std::string sanitize_block_label(std::string_view label);
llvm::Constant* float_constant(
    llvm::LLVMContext& context, std::string_view text, std::string_view normalized_type);
llvm::Constant* integer_constant(
    llvm::LLVMContext& context, const IntegerLiteralValue& value, unsigned width);

} // namespace claw::codegen::direct
