#include "claw_backend/codegen/direct/builder_internal.h"
#include "claw_backend/codegen/direct/types.h"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <stdexcept>
#include <string>
#include <vector>

namespace claw::codegen::direct {
namespace {

bool is_builtin_show_scalar(const std::string& stripped) {
    return stripped == "Bool" || stripped == "Char" ||
        stripped == "Float32" || stripped == "Float64" ||
        is_direct_integer_type(stripped);
}

// Bare declared name of a shape type text (`src.lib::Box[Int32]`
// renders as `Box`, its construction form).
std::string shape_display_name(
    const DirectProgram& program, const std::string& target) {
    std::string base = target;
    const std::size_t bracket = base.find('[');
    if (bracket != std::string::npos) {
        base = base.substr(0, bracket);
    }
    if (const LirShape* shape = find_direct_shape(program, base)) {
        return shape->name;
    }
    const std::size_t scope = base.rfind("::");
    return scope == std::string::npos ? base : base.substr(scope + 2);
}

} // namespace

llvm::Function* ModuleBuilder::show_function(std::string_view type_text) {
    const std::string key =
        strip_direct_ref(normalize_direct_type(type_text));
    if (const auto found = show_functions.find(key);
        found != show_functions.end()) {
        return found->second;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(context);
    auto* function_type =
        llvm::FunctionType::get(buffer_type, {pointer_type}, false);
    const std::string symbol =
        "claw.show." + std::to_string(show_functions.size());
    auto* function = llvm::Function::Create(
        function_type, llvm::GlobalValue::InternalLinkage, symbol,
        module.get());
    show_functions.emplace(key, function);
    show_function_queue.push_back(key);
    return function;
}

void ModuleBuilder::build_show_functions() {
    // Drain until empty: a Show body can queue the glue for a
    // nested derived field/payload type it renders. A
    // hand-written field/payload queues nothing: its rendering
    // is a call to the method itself.
    for (std::size_t i = 0; i < show_function_queue.size(); ++i) {
        const std::string type_text = show_function_queue[i];
        llvm::Function* function = show_functions.at(type_text);
        LirFunction synthetic;
        synthetic.name = function->getName().str();
        FunctionBuilder builder(*this, synthetic);
        builder.llvm_function = function;
        auto* entry = llvm::BasicBlock::Create(context, "entry", function);
        builder.builder.SetInsertPoint(entry);
        llvm::Value* result =
            builder.emit_show_body(function->getArg(0), type_text);
        builder.builder.CreateRet(result);
    }
    show_function_queue.clear();
}

// Assemble parts into one owned String: exact-size allocation,
// one copy per part, then every owned temporary buffer is freed
// exactly once. Shared by f-string expansion and derived Show.
llvm::Value* FunctionBuilder::assemble_show_string(
    const std::vector<ShowTextPart>& parts) {
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    llvm::Value* total = builder.getInt64(0);
    for (const ShowTextPart& part : parts) {
        total = builder.CreateAdd(total, part.length, temp_name("show.total"));
    }
    // Empty text still allocates one byte, like String.from, so
    // the buffer pointer is always freeable and never null.
    llvm::Value* is_empty = builder.CreateICmpEQ(
        total, builder.getInt64(0), temp_name("show.empty"));
    llvm::Value* capacity = builder.CreateSelect(
        is_empty, builder.getInt64(1), total, temp_name("show.capacity"));
    llvm::Value* data = builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.alloc", pointer_type, {i64_type}),
        {capacity}, temp_name("show.data"));
    llvm::Value* offset = builder.getInt64(0);
    for (const ShowTextPart& part : parts) {
        llvm::Value* destination = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), data, {offset},
            temp_name("show.copy.dst"));
        builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.copy", void_type,
                {pointer_type, pointer_type, i64_type}),
            {destination, part.data, part.length});
        offset =
            builder.CreateAdd(offset, part.length, temp_name("show.offset"));
    }
    for (const ShowTextPart& part : parts) {
        if (part.owned != nullptr) {
            builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.string.free", void_type, {pointer_type}),
                {part.owned});
        }
    }
    llvm::Value* first = builder.CreateInsertValue(
        llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
        temp_name("show.first"));
    llvm::Value* second = builder.CreateInsertValue(
        first, total, {1}, temp_name("show.second"));
    return builder.CreateInsertValue(
        second, capacity, {2}, temp_name("show.string"));
}

void FunctionBuilder::append_show_literal(
    std::vector<ShowTextPart>& parts, const std::string& text) {
    if (text.empty()) {
        return;
    }
    llvm::GlobalVariable* global = module_builder.intern_string(text, text);
    auto* array_type = llvm::cast<llvm::ArrayType>(global->getValueType());
    llvm::Value* pointer = builder.CreateInBoundsGEP(
        array_type, global, {builder.getInt64(0), builder.getInt64(0)},
        temp_name("show.literal.ptr"));
    parts.push_back(ShowTextPart{
        pointer, builder.getInt64(static_cast<std::int64_t>(text.size())),
        nullptr});
}

// Append one value's Show text. Admission proved the type
// (direct_show_supported); the value is borrowed, never dropped
// here, a nested derived aggregate renders through its
// outlined Show function, and a hand-written Show dispatches
// to its method -- both into a temporary the assembly frees.
void FunctionBuilder::append_show_part(
    std::vector<ShowTextPart>& parts, llvm::Value* address,
    std::string_view type_text) {
    const std::string normalized = normalize_direct_type(type_text);
    if (is_direct_ref_type(normalized)) {
        auto* pointer_type =
            llvm::PointerType::getUnqual(module_builder.context);
        llvm::LoadInst* owner = builder.CreateLoad(
            pointer_type, address, temp_name("show.borrow.ptr"));
        owner->setAlignment(llvm::Align(8));
        append_show_part(parts, owner, strip_direct_ref(normalized));
        return;
    }
    const std::string stripped = normalized;
    if (stripped == "Unit") {
        append_show_literal(parts, "()");
        return;
    }
    if (stripped == "Str" || stripped == "String") {
        // Borrowed bytes, exactly as f-string interpolation reads
        // them: no quoting, the owner keeps its buffer.
        llvm::Value* aggregate =
            load_from(address, stripped, temp_name("show.text"));
        llvm::Value* data = builder.CreateExtractValue(
            aggregate, {0}, temp_name("show.text.ptr"));
        llvm::Value* length = builder.CreateExtractValue(
            aggregate, {1}, temp_name("show.text.len"));
        parts.push_back(ShowTextPart{data, length, nullptr});
        return;
    }
    if (is_builtin_show_scalar(stripped)) {
        auto* pointer_type =
            llvm::PointerType::getUnqual(module_builder.context);
        auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
        // 64 bytes covers every show kind (widest: Int128).
        llvm::Value* buffer = create_entry_alloca(
            llvm::ArrayType::get(
                llvm::Type::getInt8Ty(module_builder.context), 64),
            8, temp_name("show.scalar.buffer"));
        llvm::Value* value =
            load_from(address, stripped, temp_name("show.scalar"));
        llvm::Function* show = module_builder.runtime_function(
            runtime_show_symbol(stripped), i64_type,
            {llvm_type(stripped), pointer_type});
        if (runtime_print_is_signext(stripped)) {
            show->addParamAttr(0, llvm::Attribute::SExt);
        }
        if (runtime_print_is_zeroext(stripped)) {
            show->addParamAttr(0, llvm::Attribute::ZExt);
        }
        llvm::CallInst* rendered = builder.CreateCall(
            show, {value, buffer}, temp_name("show.scalar.len"));
        if (runtime_print_is_signext(stripped)) {
            rendered->addParamAttr(0, llvm::Attribute::SExt);
        }
        if (runtime_print_is_zeroext(stripped)) {
            rendered->addParamAttr(0, llvm::Attribute::ZExt);
        }
        parts.push_back(ShowTextPart{buffer, rendered, nullptr});
        return;
    }
    if (const LirFunction* manual = direct_manual_show_function(
            module_builder.program, stripped)) {
        // Hand-written Show dispatch: call the method on the
        // borrowed receiver, exactly as a direct `value.show()`
        // call lowers (address self for aggregates, the loaded
        // value for a by-value borrow, indirect String result
        // through a slot). The result is an owned temporary the
        // assembly frees after copying; the receiver and its
        // owned fields are never dropped here.
        llvm::Function* callee =
            module_builder.functions_by_symbol.at(manual->linkage.symbol);
        const LirParam& self = manual->params.front();
        llvm::Value* receiver =
            param_is_address(module_builder.program, self)
                ? address
                : load_from(address, stripped, temp_name("show.manual.self"));
        llvm::Value* rendered = nullptr;
        if (manual->returnPassKind == AbiPassKind::Indirect) {
            llvm::Value* slot = create_entry_alloca(
                module_builder.buffer_type, 8,
                temp_name("show.manual.result.addr"));
            builder.CreateCall(callee, {slot, receiver});
            llvm::LoadInst* loaded = builder.CreateLoad(
                module_builder.buffer_type, slot,
                temp_name("show.manual.result"));
            loaded->setAlignment(llvm::Align(8));
            rendered = loaded;
        } else {
            rendered = builder.CreateCall(
                callee, {receiver}, temp_name("show.manual.result"));
        }
        llvm::Value* data = builder.CreateExtractValue(
            rendered, {0}, temp_name("show.manual.ptr"));
        llvm::Value* length = builder.CreateExtractValue(
            rendered, {1}, temp_name("show.manual.len"));
        parts.push_back(ShowTextPart{data, length, data});
        return;
    }
    llvm::Value* nested = emit_show_string(address, stripped);
    llvm::Value* data = builder.CreateExtractValue(
        nested, {0}, temp_name("show.nested.ptr"));
    llvm::Value* length = builder.CreateExtractValue(
        nested, {1}, temp_name("show.nested.len"));
    parts.push_back(ShowTextPart{data, length, data});
}

llvm::Value* FunctionBuilder::emit_show_string(
    llvm::Value* address, std::string_view type_text) {
    llvm::Function* function = module_builder.show_function(type_text);
    return builder.CreateCall(function, {address}, temp_name("show.call"));
}

llvm::Value* FunctionBuilder::emit_show_owned(
    llvm::Value* address, std::string_view type_text) {
    const std::string normalized = normalize_direct_type(type_text);
    if (is_direct_ref_type(normalized)) {
        auto* pointer_type =
            llvm::PointerType::getUnqual(module_builder.context);
        llvm::LoadInst* owner = builder.CreateLoad(
            pointer_type, address, temp_name("show.borrow.ptr"));
        owner->setAlignment(llvm::Align(8));
        return emit_show_owned(owner, strip_direct_ref(normalized));
    }
    const std::string stripped = normalized;
    // A hand-written Show element/endpoint dispatches to its
    // method (append_show_part), never to the outlined
    // construction-form glue a derived type renders through:
    // `Vec[Secret]` is `vec[secret(7)]`, not the shape's
    // construction form. Scalars/text/Unit take the same path.
    if (stripped == "Unit" || stripped == "Str" || stripped == "String" ||
        is_builtin_show_scalar(stripped) ||
        direct_manual_show_function(module_builder.program, stripped) !=
            nullptr) {
        std::vector<ShowTextPart> parts;
        append_show_part(parts, address, stripped);
        return assemble_show_string(parts);
    }
    return emit_show_string(address, stripped);
}

ShowBufferState FunctionBuilder::create_show_buffer() {
    auto* pointer_type =
        llvm::PointerType::getUnqual(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    ShowBufferState state;
    state.data_slot = create_entry_alloca(
        pointer_type, 8, temp_name("show.buffer.data.addr"));
    state.length_slot = create_entry_alloca(
        i64_type, 8, temp_name("show.buffer.len.addr"));
    state.capacity_slot = create_entry_alloca(
        i64_type, 8, temp_name("show.buffer.cap.addr"));
    llvm::Value* data = builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.alloc", pointer_type, {i64_type}),
        {builder.getInt64(32)}, temp_name("show.buffer.data"));
    builder.CreateStore(data, state.data_slot);
    builder.CreateStore(builder.getInt64(0), state.length_slot);
    builder.CreateStore(builder.getInt64(32), state.capacity_slot);
    return state;
}

void FunctionBuilder::append_show_buffer(
    ShowBufferState& state, llvm::Value* data, llvm::Value* length) {
    auto* pointer_type =
        llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    llvm::Value* current_length = builder.CreateLoad(
        i64_type, state.length_slot, temp_name("show.buffer.len"));
    llvm::Value* needed = builder.CreateAdd(
        current_length, length, temp_name("show.buffer.needed"));
    llvm::Value* capacity = builder.CreateLoad(
        i64_type, state.capacity_slot, temp_name("show.buffer.cap"));
    llvm::BasicBlock* grow_block = inline_block("show.buffer.grow");
    llvm::BasicBlock* join_block = inline_block("show.buffer.join");
    builder.CreateCondBr(
        builder.CreateICmpUGT(needed, capacity, temp_name("show.buffer.full")),
        grow_block, join_block);
    builder.SetInsertPoint(grow_block);
    // Geometric growth, at least the needed size: every byte
    // appended is copied a bounded number of times, and the
    // sizes are bounded by the allocations that produced them.
    llvm::Value* doubled = builder.CreateMul(
        capacity, builder.getInt64(2), temp_name("show.buffer.doubled"));
    llvm::Value* grown_capacity = builder.CreateSelect(
        builder.CreateICmpUGT(doubled, needed, temp_name("show.buffer.fits")),
        doubled, needed, temp_name("show.buffer.grown.cap"));
    llvm::Value* grown = builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.alloc", pointer_type, {i64_type}),
        {grown_capacity}, temp_name("show.buffer.grown"));
    llvm::Value* old_data = builder.CreateLoad(
        pointer_type, state.data_slot, temp_name("show.buffer.old"));
    builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.copy", void_type,
            {pointer_type, pointer_type, i64_type}),
        {grown, old_data, current_length});
    builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.free", void_type, {pointer_type}),
        {old_data});
    builder.CreateStore(grown, state.data_slot);
    builder.CreateStore(grown_capacity, state.capacity_slot);
    builder.CreateBr(join_block);
    builder.SetInsertPoint(join_block);
    llvm::Value* base = builder.CreateLoad(
        pointer_type, state.data_slot, temp_name("show.buffer.base"));
    llvm::Value* destination = builder.CreateInBoundsGEP(
        llvm::Type::getInt8Ty(module_builder.context), base,
        {current_length}, temp_name("show.buffer.dst"));
    builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.copy", void_type,
            {pointer_type, pointer_type, i64_type}),
        {destination, data, length});
    builder.CreateStore(needed, state.length_slot);
}

void FunctionBuilder::append_show_buffer_literal(
    ShowBufferState& state, const std::string& text) {
    if (text.empty()) {
        return;
    }
    llvm::GlobalVariable* global = module_builder.intern_string(text, text);
    auto* array_type = llvm::cast<llvm::ArrayType>(global->getValueType());
    llvm::Value* pointer = builder.CreateInBoundsGEP(
        array_type, global, {builder.getInt64(0), builder.getInt64(0)},
        temp_name("show.buffer.literal.ptr"));
    append_show_buffer(
        state, pointer,
        builder.getInt64(static_cast<std::int64_t>(text.size())));
}

void FunctionBuilder::append_show_buffer_owned(
    ShowBufferState& state, llvm::Value* owned_string) {
    auto* pointer_type =
        llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    llvm::Value* data = builder.CreateExtractValue(
        owned_string, {0}, temp_name("show.buffer.owned.ptr"));
    llvm::Value* length = builder.CreateExtractValue(
        owned_string, {1}, temp_name("show.buffer.owned.len"));
    append_show_buffer(state, data, length);
    builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.free", void_type, {pointer_type}),
        {data});
}

llvm::Value* FunctionBuilder::finish_show_buffer(ShowBufferState& state) {
    auto* pointer_type =
        llvm::PointerType::getUnqual(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    llvm::Value* data = builder.CreateLoad(
        pointer_type, state.data_slot, temp_name("show.buffer.result.ptr"));
    llvm::Value* length = builder.CreateLoad(
        i64_type, state.length_slot, temp_name("show.buffer.result.len"));
    llvm::Value* capacity = builder.CreateLoad(
        i64_type, state.capacity_slot, temp_name("show.buffer.result.cap"));
    llvm::Value* first = builder.CreateInsertValue(
        llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
        temp_name("show.buffer.first"));
    llvm::Value* second = builder.CreateInsertValue(
        first, length, {1}, temp_name("show.buffer.second"));
    return builder.CreateInsertValue(
        second, capacity, {2}, temp_name("show.buffer.string"));
}

// Construction form (Setya, 2026-12-23): a shape prints as it is
// constructed, `Point { x: 1, y: 2 }` (an empty shape
// `Empty { }`), a choice as its variant, `ok(1)` / `none`, a
// tuple as `(1, true)`, a Vec as `vec[1, 2]`, an Array and a
// Span (no literal of its own; the viewed elements) as
// `[1, 2]`, a Range as `1..4` / `1..=4`. Field/payload/element
// text recurses through each member's own Show with no extra
// quoting, so a String or Char member appears as itself.
llvm::Value* FunctionBuilder::emit_show_body(
    llvm::Value* address, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const DirectTypeInfo info = type_info(target);
    if (info.kind == DirectTypeKind::Shape ||
        info.kind == DirectTypeKind::Tuple) {
        std::vector<ShowTextPart> parts;
        if (info.kind == DirectTypeKind::Shape) {
            append_show_literal(
                parts,
                shape_display_name(module_builder.program, target) + " { ");
            if (info.fields.empty()) {
                append_show_literal(parts, "}");
                return assemble_show_string(parts);
            }
        } else {
            append_show_literal(parts, "(");
        }
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
            if (i != 0) {
                append_show_literal(parts, ", ");
            }
            if (info.kind == DirectTypeKind::Shape) {
                append_show_literal(parts, info.fields[i].name + ": ");
            }
            llvm::Value* field = builder.CreateInBoundsGEP(
                abi_type(target), address,
                {builder.getInt32(0),
                 builder.getInt32(static_cast<unsigned>(i))},
                temp_name("show.field.ptr"));
            append_show_part(parts, field, info.fields[i].type);
        }
        append_show_literal(
            parts, info.kind == DirectTypeKind::Shape ? " }" : ")");
        return assemble_show_string(parts);
    }
    if (info.kind == DirectTypeKind::Choice) {
        llvm::Value* slot = create_entry_alloca(
            module_builder.buffer_type, 8, temp_name("show.choice.slot"));
        llvm::Value* tag_ptr = builder.CreateInBoundsGEP(
            abi_type(target), address,
            {builder.getInt32(0), builder.getInt32(0)},
            temp_name("show.choice.tag.ptr"));
        llvm::LoadInst* tag = builder.CreateLoad(
            llvm::Type::getInt32Ty(module_builder.context), tag_ptr,
            temp_name("show.choice.tag"));
        tag->setAlignment(llvm::Align(info.tag_size_bytes));
        llvm::Value* payload_base = address;
        if (info.payload_size_bytes != 0) {
            const std::size_t padding =
                info.payload_offset_bytes > info.tag_size_bytes
                    ? info.payload_offset_bytes - info.tag_size_bytes
                    : 0;
            const unsigned payload_index = padding > 0 ? 2 : 1;
            llvm::Value* payload_slot = builder.CreateInBoundsGEP(
                abi_type(target), address,
                {builder.getInt32(0), builder.getInt32(payload_index)},
                temp_name("show.choice.payload.slot"));
            auto* payload_array = llvm::ArrayType::get(
                llvm::Type::getInt8Ty(module_builder.context),
                info.payload_size_bytes);
            payload_base = builder.CreateInBoundsGEP(
                payload_array, payload_slot,
                {builder.getInt32(0), builder.getInt64(0)},
                temp_name("show.choice.payload.base"));
        }
        llvm::BasicBlock* merge = inline_block("show.choice.merge");
        llvm::BasicBlock* unreachable = inline_block("show.choice.bad-tag");
        std::vector<llvm::BasicBlock*> case_blocks;
        for (const DirectCaseInfo& item : info.cases) {
            (void)item;
            case_blocks.push_back(inline_block("show.choice.case"));
        }
        llvm::SwitchInst* switch_inst = builder.CreateSwitch(
            tag, unreachable,
            static_cast<unsigned>(info.cases.size()));
        for (std::size_t i = 0; i < info.cases.size(); ++i) {
            switch_inst->addCase(
                builder.getInt32(static_cast<unsigned>(i)), case_blocks[i]);
        }
        builder.SetInsertPoint(unreachable);
        builder.CreateUnreachable();
        for (std::size_t i = 0; i < info.cases.size(); ++i) {
            const DirectCaseInfo& item = info.cases[i];
            builder.SetInsertPoint(case_blocks[i]);
            std::vector<ShowTextPart> parts;
            append_show_literal(parts, item.name);
            if (!item.payload_types.empty()) {
                append_show_literal(parts, "(");
                for (std::size_t p = 0; p < item.payload_types.size(); ++p) {
                    if (p != 0) {
                        append_show_literal(parts, ", ");
                    }
                    const DirectFieldInfo& field = item.payload_fields[p];
                    llvm::Value* payload = builder.CreateInBoundsGEP(
                        llvm::Type::getInt8Ty(module_builder.context),
                        payload_base,
                        {builder.getInt64(
                            static_cast<std::int64_t>(field.offset_bytes))},
                        temp_name("show.choice.payload.ptr"));
                    append_show_part(parts, payload, field.type);
                }
                append_show_literal(parts, ")");
            }
            llvm::Value* rendered = assemble_show_string(parts);
            llvm::StoreInst* store = builder.CreateStore(rendered, slot);
            store->setAlignment(llvm::Align(8));
            builder.CreateBr(merge);
        }
        builder.SetInsertPoint(merge);
        llvm::LoadInst* result = builder.CreateLoad(
            module_builder.buffer_type, slot, temp_name("show.choice"));
        result->setAlignment(llvm::Align(8));
        return result;
    }
    if (info.kind == DirectTypeKind::Vec ||
        info.kind == DirectTypeKind::Array ||
        info.kind == DirectTypeKind::Span) {
        // Construction form: Vec prints its literal `vec[1, 2]`;
        // Array prints its literal `[1, 2]`, and Span -- which
        // has no literal of its own -- prints the elements it
        // views in the same bracket element form (owner and
        // capacity are not part of the value). Elements recurse
        // through their own Show unquoted; the container and
        // its elements are borrowed, never dropped here, and
        // each element temporary is freed after its copy.
        auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
        llvm::Value* data = address;
        llvm::Value* count =
            builder.getInt64(static_cast<std::int64_t>(info.array_length));
        if (info.kind != DirectTypeKind::Array) {
            llvm::Value* header =
                load_from(address, target, temp_name("show.container.header"));
            data = builder.CreateExtractValue(
                header, {0}, temp_name("show.container.data"));
            count = builder.CreateExtractValue(
                header, {1}, temp_name("show.container.len"));
        }
        ShowBufferState buffer = create_show_buffer();
        append_show_buffer_literal(
            buffer, info.kind == DirectTypeKind::Vec ? "vec[" : "[");
        llvm::Value* index_slot = create_entry_alloca(
            i64_type, 8, temp_name("show.container.index.addr"));
        builder.CreateStore(builder.getInt64(0), index_slot);
        llvm::BasicBlock* cond_block = inline_block("show.container.cond");
        llvm::BasicBlock* body_block = inline_block("show.container.body");
        llvm::BasicBlock* element_block =
            inline_block("show.container.element");
        llvm::BasicBlock* done_block = inline_block("show.container.done");
        builder.CreateBr(cond_block);
        builder.SetInsertPoint(cond_block);
        llvm::Value* index = builder.CreateLoad(
            i64_type, index_slot, temp_name("show.container.index"));
        builder.CreateCondBr(
            builder.CreateICmpULT(
                index, count, temp_name("show.container.more")),
            body_block, done_block);
        builder.SetInsertPoint(body_block);
        llvm::BasicBlock* separator_block =
            inline_block("show.container.separator");
        builder.CreateCondBr(
            builder.CreateICmpNE(
                index, builder.getInt64(0),
                temp_name("show.container.not.first")),
            separator_block, element_block);
        builder.SetInsertPoint(separator_block);
        append_show_buffer_literal(buffer, ", ");
        builder.CreateBr(element_block);
        builder.SetInsertPoint(element_block);
        llvm::Value* element = builder.CreateInBoundsGEP(
            slot_abi_type(info.element_type), data, {index},
            temp_name("show.container.element.ptr"));
        append_show_buffer_owned(
            buffer, emit_show_owned(element, info.element_type));
        builder.CreateStore(
            builder.CreateAdd(
                index, builder.getInt64(1),
                temp_name("show.container.next")),
            index_slot);
        builder.CreateBr(cond_block);
        builder.SetInsertPoint(done_block);
        append_show_buffer_literal(buffer, "]");
        return finish_show_buffer(buffer);
    }
    if (info.kind == DirectTypeKind::Range) {
        // Construction form exactly: `1..4` half-open,
        // `1..=4` inclusive, endpoints through their own Show.
        ShowBufferState buffer = create_show_buffer();
        llvm::Value* start = builder.CreateInBoundsGEP(
            abi_type(target), address,
            {builder.getInt32(0), builder.getInt32(0)},
            temp_name("show.range.start.ptr"));
        append_show_buffer_owned(
            buffer, emit_show_owned(start, info.element_type));
        llvm::Value* inclusive_ptr = builder.CreateInBoundsGEP(
            abi_type(target), address,
            {builder.getInt32(0), builder.getInt32(2)},
            temp_name("show.range.inclusive.ptr"));
        llvm::LoadInst* inclusive = builder.CreateLoad(
            llvm::Type::getInt1Ty(module_builder.context), inclusive_ptr,
            temp_name("show.range.inclusive"));
        inclusive->setAlignment(llvm::Align(1));
        llvm::BasicBlock* inclusive_block =
            inline_block("show.range.inclusive");
        llvm::BasicBlock* exclusive_block =
            inline_block("show.range.exclusive");
        llvm::BasicBlock* join_block = inline_block("show.range.join");
        builder.CreateCondBr(inclusive, inclusive_block, exclusive_block);
        builder.SetInsertPoint(inclusive_block);
        append_show_buffer_literal(buffer, "..=");
        builder.CreateBr(join_block);
        builder.SetInsertPoint(exclusive_block);
        append_show_buffer_literal(buffer, "..");
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        llvm::Value* end = builder.CreateInBoundsGEP(
            abi_type(target), address,
            {builder.getInt32(0), builder.getInt32(1)},
            temp_name("show.range.end.ptr"));
        append_show_buffer_owned(
            buffer, emit_show_owned(end, info.element_type));
        return finish_show_buffer(buffer);
    }
    throw std::runtime_error(
        "internal compiler error: Show on type '" + target +
        "' reached native code generation outside the admitted "
        "surface (direct_show_supported).");
}

} // namespace claw::codegen::direct
