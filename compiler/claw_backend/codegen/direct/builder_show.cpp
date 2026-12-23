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
    // nested derived field/payload type it renders.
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
// here, and a nested aggregate renders through its outlined
// Show function into a temporary the assembly frees.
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

// Construction form (Setya, 2026-12-23): a shape prints as it is
// constructed, `Point { x: 1, y: 2 }` (an empty shape
// `Empty { }`), a choice as its variant, `ok(1)` / `none`, a
// tuple as `(1, true)`. Field/payload text recurses through
// each member's own Show with no extra quoting, so a String or
// Char field appears as itself.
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
    throw std::runtime_error(
        "internal compiler error: Show on type '" + target +
        "' reached native code generation outside the admitted "
        "surface (direct_show_supported).");
}

} // namespace claw::codegen::direct
