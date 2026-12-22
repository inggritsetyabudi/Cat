#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/NoFolder.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace claw::codegen::direct {

namespace {

std::size_t round_up_to(std::size_t value, std::size_t align) {
    return align == 0 ? value : ((value + align - 1) / align) * align;
}

} // namespace

void ModuleBuilder::prepare_closures() {
    auto* pointer_type = llvm::PointerType::getUnqual(context);
    for (const LirFunction* function : program.functions) {
        for (const LirBlock& block : function->blocks) {
            for (const LirInst& inst : block.insts) {
                const auto* call = std::get_if<LirCallInst>(&inst);
                if (call == nullptr || !call->builtinTag.has_value() ||
                    (*call->builtinTag != "Closure.create" &&
                     *call->builtinTag != "Closure.create_move")) {
                    continue;
                }
                const std::string& symbol = call->calleeSymbol;
                if (closures_by_symbol.contains(symbol)) {
                    continue;
                }
                const DirectTypeInfo fn_type = type_info(call->type);
                ClosureEnvInfo info;
                info.fn_param_types = fn_type.fn_param_types;
                info.fn_return_type = fn_type.fn_return_type;
                // Environment layout: drop-function header word,
                // then captures at natural alignment.
                std::size_t offset = 8;
                for (const LirValue& capture : call->args) {
                    const std::string capture_type =
                        normalize_direct_type(capture.type);
                    ClosureEnvInfo::Capture entry;
                    entry.mutated = capture_type.rfind("ref mut ", 0) == 0;
                    entry.type = strip_direct_ref(capture_type);
                    const DirectTypeInfo capture_info = type_info(entry.type);
                    info.env_align_bytes =
                        std::max(info.env_align_bytes, capture_info.align_bytes);
                    offset = round_up_to(offset, capture_info.align_bytes);
                    entry.offset_bytes = offset;
                    offset += capture_info.size_bytes;
                    info.captures.push_back(std::move(entry));
                }
                info.env_size_bytes = round_up_to(offset, info.env_align_bytes);

                std::vector<llvm::Type*> thunk_params = {pointer_type};
                for (const std::string& param : info.fn_param_types) {
                    thunk_params.push_back(abi_type(param));
                }
                // A Unit return is void at the signature, like a
                // named function; [0 x i8] is only stored Unit.
                auto* thunk_type = llvm::FunctionType::get(
                    info.fn_return_type == "Unit"
                        ? llvm::Type::getVoidTy(context)
                        : abi_type(info.fn_return_type),
                    thunk_params, false);
                info.thunk = llvm::Function::Create(
                    thunk_type, llvm::GlobalValue::InternalLinkage,
                    symbol + ".thunk", module.get());
                if (!info.captures.empty()) {
                    auto* drop_type = llvm::FunctionType::get(
                        llvm::Type::getVoidTy(context), {pointer_type}, false);
                    info.drop_function = llvm::Function::Create(
                        drop_type, llvm::GlobalValue::InternalLinkage,
                        symbol + ".drop", module.get());
                }
                closures_by_symbol.emplace(symbol, std::move(info));
            }
        }
    }
}

void ModuleBuilder::build_closure_functions() {
    auto* pointer_type = llvm::PointerType::getUnqual(context);
    auto* void_type = llvm::Type::getVoidTy(context);
    auto* i8_type = llvm::Type::getInt8Ty(context);
    for (auto& [symbol, info] : closures_by_symbol) {
        // Thunk: uniform closure ABI code(env, args...) forwards
        // captures out of the environment to the outlined body.
        {
            llvm::Function* thunk = info.thunk;
            auto* entry = llvm::BasicBlock::Create(context, "entry", thunk);
            llvm::IRBuilder<llvm::NoFolder> builder(context);
            builder.SetInsertPoint(entry);
            llvm::Value* env = thunk->getArg(0);
            env->setName("env");
            std::vector<llvm::Value*> arguments;
            for (const ClosureEnvInfo::Capture& capture : info.captures) {
                llvm::Value* slot = builder.CreateInBoundsGEP(
                    i8_type, env, {builder.getInt64(capture.offset_bytes)},
                    "capture.slot");
                if (capture.mutated) {
                    arguments.push_back(slot);
                } else {
                    llvm::LoadInst* load = builder.CreateLoad(
                        abi_type(capture.type), slot, "capture");
                    load->setAlignment(
                        llvm::Align(type_info(capture.type).align_bytes));
                    arguments.push_back(load);
                }
            }
            for (std::size_t i = 0; i < info.fn_param_types.size(); ++i) {
                arguments.push_back(thunk->getArg(i + 1));
            }
            llvm::Function* outlined = functions_by_symbol.at(symbol);
            if (info.fn_return_type == "Unit") {
                builder.CreateCall(outlined, arguments);
                builder.CreateRetVoid();
            } else {
                llvm::Value* result =
                    builder.CreateCall(outlined, arguments, "result");
                builder.CreateRet(result);
            }
        }
        // Environment drop: drop the captures exactly once, in
        // reverse capture order, then free the heap environment.
        // This function is named only by a heap (`move`)
        // environment header; a borrow environment carries a null
        // header, so dropping a borrow closure never drops the
        // owner's captures or frees the creator's stack slot.
        if (info.drop_function != nullptr) {
            llvm::Function* drop = info.drop_function;
            LirFunction synthetic;
            synthetic.name = drop->getName().str();
            FunctionBuilder builder(*this, synthetic);
            builder.llvm_function = drop;
            auto* entry = llvm::BasicBlock::Create(context, "entry", drop);
            builder.builder.SetInsertPoint(entry);
            llvm::Value* env = drop->getArg(0);
            env->setName("env");
            for (std::size_t i = info.captures.size(); i-- > 0;) {
                const ClosureEnvInfo::Capture& capture = info.captures[i];
                llvm::Value* slot = builder.builder.CreateInBoundsGEP(
                    i8_type, env, {builder.builder.getInt64(capture.offset_bytes)},
                    "capture.drop.slot");
                builder.emit_owned_drop(capture.type, slot);
            }
            builder.builder.CreateCall(
                runtime_function(
                    "claw.runtime.closure.free", void_type, {pointer_type}),
                {env});
            builder.builder.CreateRetVoid();
        }
    }
}

void FunctionBuilder::build_closure_builtin(
    const LirCallInst& call, const std::string& tag) {
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    auto* i8_type = llvm::Type::getInt8Ty(module_builder.context);

    if (tag == "Closure.call") {
        const LirValue& receiver = *call.builtinReceiver;
        // Borrowed closure receiver: strip the ref spelling to the
        // fat-pointer signature (see admission_closure.cpp).
        const std::string receiver_type =
            strip_direct_ref(normalize_direct_type(receiver.type));
        const DirectTypeInfo fn_type = type_info(receiver_type);
        llvm::Value* closure = materialize_for(receiver, receiver_type);
        llvm::Value* code =
            builder.CreateExtractValue(closure, {0}, temp_name("closure.code"));
        llvm::Value* env =
            builder.CreateExtractValue(closure, {1}, temp_name("closure.env"));
        std::vector<llvm::Type*> param_types = {pointer_type};
        std::vector<llvm::Value*> arguments = {env};
        for (std::size_t i = 0; i < fn_type.fn_param_types.size(); ++i) {
            param_types.push_back(abi_type(fn_type.fn_param_types[i]));
            arguments.push_back(
                materialize_for(call.args[i], fn_type.fn_param_types[i]));
        }
        const bool unit_return = fn_type.fn_return_type == "Unit";
        auto* function_type = llvm::FunctionType::get(
            unit_return ? void_type : abi_type(fn_type.fn_return_type),
            param_types, false);
        if (call.result.has_value() && !unit_return) {
            values_by_identity[*call.result] = builder.CreateCall(
                function_type, code, arguments,
                sanitize_local_name(*call.result));
        } else {
            builder.CreateCall(function_type, code, arguments);
            if (call.result.has_value()) {
                values_by_identity[*call.result] =
                    llvm::PoisonValue::get(abi_type(fn_type.fn_return_type));
            }
        }
        return;
    }

    // Closure.create / Closure.create_move.
    const auto found = module_builder.closures_by_symbol.find(call.calleeSymbol);
    if (found == module_builder.closures_by_symbol.end()) {
        throw std::runtime_error(
            "internal compiler error: closure creation without a "
            "prepared environment: '" +
            call.calleeSymbol + "'.");
    }
    const ModuleBuilder::ClosureEnvInfo& info = found->second;
    const bool is_move = tag == "Closure.create_move";
    llvm::Value* env = nullptr;
    if (info.captures.empty()) {
        env = llvm::ConstantPointerNull::get(pointer_type);
    } else if (is_move) {
        // Move capture owns its environment on the heap so the
        // closure may escape its creator; the header names the
        // drop function that frees it exactly once.
        env = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.closure.alloc", pointer_type, {i64_type}),
            {builder.getInt64(info.env_size_bytes)}, temp_name("closure.env"));
        llvm::StoreInst* header = builder.CreateStore(info.drop_function, env);
        header->setAlignment(llvm::Align(8));
    } else {
        // Borrow capture: the environment lives in the creator's
        // frame (entry-block alloca, so creation in a loop does not
        // grow the stack) and its null drop header makes dropping
        // the closure value a no-op.
        env = create_entry_alloca(
            llvm::ArrayType::get(i8_type, info.env_size_bytes),
            info.env_align_bytes, temp_name("closure.env.addr"));
        llvm::StoreInst* header = builder.CreateStore(
            llvm::ConstantPointerNull::get(pointer_type), env);
        header->setAlignment(llvm::Align(8));
    }
    for (std::size_t i = 0; i < info.captures.size(); ++i) {
        const ModuleBuilder::ClosureEnvInfo::Capture& capture = info.captures[i];
        llvm::Value* slot = builder.CreateInBoundsGEP(
            i8_type, env, {builder.getInt64(capture.offset_bytes)},
            temp_name("closure.capture.slot"));
        llvm::StoreInst* store = builder.CreateStore(
            materialize_for(call.args[i], capture.type), slot);
        store->setAlignment(llvm::Align(type_info(capture.type).align_bytes));
    }
    llvm::Value* first = builder.CreateInsertValue(
        llvm::PoisonValue::get(abi_type(call.type)), info.thunk, {0},
        temp_name("closure.value"));
    values_by_identity[*call.result] = builder.CreateInsertValue(
        first, env, {1}, sanitize_local_name(*call.result));
    (void)void_type;
}

void FunctionBuilder::emit_closure_drop(
    std::string_view type_text, llvm::Value* address) {
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    llvm::Value* value = load_from(address, type_text, temp_name("load"));
    llvm::Value* env =
        builder.CreateExtractValue(value, {1}, temp_name("closure.drop.env"));
    llvm::BasicBlock* check_block = inline_block("drop.closure.check");
    llvm::BasicBlock* drop_block = inline_block("drop.closure.env");
    llvm::BasicBlock* done_block = inline_block("drop.closure.done");
    builder.CreateCondBr(
        builder.CreateICmpNE(
            env, llvm::ConstantPointerNull::get(pointer_type),
            temp_name("closure.drop.has_env")),
        check_block, done_block);
    builder.SetInsertPoint(check_block);
    llvm::LoadInst* drop_function =
        builder.CreateLoad(pointer_type, env, temp_name("closure.drop.fn"));
    drop_function->setAlignment(llvm::Align(8));
    builder.CreateCondBr(
        builder.CreateICmpNE(
            drop_function, llvm::ConstantPointerNull::get(pointer_type),
            temp_name("closure.drop.has_fn")),
        drop_block, done_block);
    builder.SetInsertPoint(drop_block);
    auto* drop_type =
        llvm::FunctionType::get(void_type, {pointer_type}, false);
    builder.CreateCall(drop_type, drop_function, {env});
    builder.CreateBr(done_block);
    builder.SetInsertPoint(done_block);
}

} // namespace claw::codegen::direct
