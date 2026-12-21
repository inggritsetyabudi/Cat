#pragma once

// Helper internal admission direct, dipakai bersama file admission_*.cpp.
#include "claw_backend/codegen/direct/admission.h"

#include <cstddef>
#include <optional>
#include <utility>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace claw::codegen::direct {

using namespace claw::frontend;

namespace admission_detail {

struct Definition {
    enum class Kind { Param, Object, Ssa, Binding, PhiControl };
    Kind kind = Kind::Ssa;
    std::string normalized_type;
    std::size_t block_index = 0;
    std::size_t inst_index = 0;
    // The identity holds an address (indirect/borrow-pointer parameter,
    // choice construction, indirect call result, Anchor.get result)
    // rather than an SSA value; materializing it loads the stripped type.
    bool is_address = false;
    // Ok binding of a try without a success label: defined inline after
    // the try instruction, usable only later in the same block.
    bool inline_try_binding = false;
};

// One scan statement: the scan_init / iter_next pair sharing a state key.
struct ScanStateInfo {
    std::string iterable_type; // normalized, ref stripped
    std::string item_type;     // normalized
    std::string index_name;
    std::string item_identity;
    std::string index_identity;
    std::string header_label;
    bool has_next = false;
};

struct FunctionContext {
    const DirectProgram& program;
    const LirFunction& function;
    std::unordered_map<std::string, Definition> definitions;
    // Switch/try payload bindings: the same name may be bound in disjoint
    // case blocks without a binding key, so these resolve by dominance.
    std::vector<std::pair<std::string, Definition>> binding_definitions;
    std::unordered_set<std::string> defined_so_far;
    std::unordered_map<std::string, std::size_t> block_indices;
    std::unordered_map<std::string, ScanStateInfo> scan_states;
    std::unordered_set<std::string> scan_binding_identities;
    std::vector<std::vector<std::size_t>> successor_edges;
    std::vector<std::set<std::size_t>> dominators;
    std::vector<bool> reachable_blocks;
    std::string block_label;
    std::size_t block_index = 0;
    std::size_t inst_index = 0;
    // Span of the instruction currently being validated; line 0
    // outside instruction loops (signature phase).
    IrSpan inst_span;

    FunctionContext(const DirectProgram& program_, const LirFunction& function_)
        : program(program_), function(function_) {}

    // Tutor location: module:line:col of the offending instruction
    // (function declaration span only when no instruction is current).
    std::string where() const {
        const std::size_t line = inst_span.line ? inst_span.line : function.spanLine;
        const std::size_t column = inst_span.line ? inst_span.column : function.spanColumn;
        std::string at;
        if (line != 0) {
            at = (function.moduleName.empty() ? std::string{} : function.moduleName + ":") +
                std::to_string(line) + ":" + std::to_string(column) + ": ";
        }
        return at + "function '" + function.name + "' block '" + block_label + "'";
    }

    void set_inst_span(const LirInst& inst) {
        inst_span = std::visit([](const auto& value) { return value.span; }, inst);
    }
};

[[noreturn]] void reject_admission(const std::string& detail);

std::string trim_text(std::string_view text);

std::string type_base_name(std::string_view type_text);

bool starts_with(std::string_view text, std::string_view prefix);

std::string tail_segment(std::string_view text);

// Resolves an admitted type or rejects with the referencing context.
DirectTypeInfo require_admitted_type(
    const FunctionContext& context, std::string_view type_text, const std::string& role);

bool is_literal_type_name(std::string_view type_text);

// Validates one LirValue and returns its effective normalized type. An
// empty expected type means the value's own type decides (discard, runtime
// print argument, branch condition).
std::string validate_value(
    FunctionContext& context, const LirValue& value, std::string_view expected_type,
    const std::string& role);

bool is_terminator_inst(const LirInst& inst);

const char* inst_kind_name(const LirInst& inst);

void validate_builtin_call(FunctionContext& context, const LirCallInst& call);

// Closure.create / Closure.create_move / Closure.call admission
// (admission_closure.cpp): scalar captures, scalar/Str signature.
void validate_closure_builtin(
    FunctionContext& context, const LirCallInst& call, const std::string& tag);

// Returning a `fn(A) -> R` value: only a closure literal or a
// direct call result may escape in the admitted subset, so a
// borrow-capture closure can never leave its creator's frame.
void validate_closure_return(
    FunctionContext& context, const LirReturnInst& return_inst);

void validate_external_call(FunctionContext& context, const LirCallInst& call);

void validate_call(FunctionContext& context, const LirCallInst& call);

void validate_binary(FunctionContext& context, const LirBinaryInst& binary);

void validate_field(FunctionContext& context, const LirFieldInst& field);

void validate_store_field(FunctionContext& context, const LirStoreFieldInst& store);

void validate_choice_make(FunctionContext& context, const LirChoiceMakeInst& make);

void validate_switch(FunctionContext& context, const LirSwitchInst& switch_inst);

void validate_try(FunctionContext& context, const LirTryInst& try_inst);

void validate_str_range_view(FunctionContext& context, const LirStrRangeViewInst& view);

void validate_scan_init(FunctionContext& context, const LirScanInitInst& init);

void validate_iter_next(FunctionContext& context, const LirIterNextInst& iter);

void validate_index(FunctionContext& context, const LirIndexInst& index);

void validate_store_index(FunctionContext& context, const LirStoreIndexInst& store);

void validate_bounds_check(FunctionContext& context, const LirBoundsCheckInst& check);

bool definition_dominates_use(const FunctionContext& context, const Definition& definition);

// Map definitions already scanned, plus the unique payload binding whose
// block dominates the current use. std::nullopt when neither resolves or
// more than one binding candidate dominates.
std::optional<Definition> lookup_definition(
    FunctionContext& context, const std::string& identity);

void register_definition(
    FunctionContext& context, const std::string& identity, Definition definition,
    const std::string& role);

void validate_function(const DirectProgram& program, const LirFunction& function);

// CFG initialization/ownership-state verification (double drop,
// use-after-drop, uninitialized use, moved-then-dropped).
void validate_ownership_flow(FunctionContext& context);

void validate_static(const DirectProgram& program, const LirStatic& static_decl);

} // namespace admission_detail

} // namespace claw::codegen::direct
