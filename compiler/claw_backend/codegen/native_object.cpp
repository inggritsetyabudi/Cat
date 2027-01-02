#include "claw_backend/codegen/llvm.h"
#include "claw_backend/codegen/native_object_internal.h"

#include <llvm/ADT/SmallVector.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Linker/Linker.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/OptimizationLevel.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/FileUtilities.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/TargetParser/Triple.h>
#include <llvm/Transforms/IPO/GlobalDCE.h>
#include <llvm/Transforms/IPO/Internalize.h>
#include <llvm/Transforms/IPO/MergeFunctions.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>

#include <cerrno>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if LLVM_VERSION_MAJOR != 23 || LLVM_VERSION_MINOR != 1 || LLVM_VERSION_PATCH != 3
#error "Cat native object migration requires LLVM 23.1.3"
#endif
#if !(defined(__linux__) && defined(__x86_64__)) && \
    !(defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64)))
#error "Cat native object emission is gated to Linux x86_64 ELF and Windows x86_64 COFF (MSVC/UCRT)"
#endif

namespace claw::codegen {
namespace {

void verify(const llvm::Module& module) {
    std::string message;
    llvm::raw_string_ostream diagnostics(message);
    if (llvm::verifyModule(module, &diagnostics)) {
        throw std::runtime_error("Cat LLVM object verification failed: " + message);
    }
}

void publishObject(const std::filesystem::path& output, llvm::ArrayRef<char> bytes) {
    // A failed parser, verifier, optimizer or code generator must not truncate
    // a previously emitted object. The temporary file is on the same filesystem.
    int descriptor = -1;
    llvm::SmallString<256> temporary;
    if (const auto error = llvm::sys::fs::createUniqueFile(
            output.string() + ".tmp-%%%%%%", descriptor, temporary)) {
        throw std::runtime_error("Cannot stage Cat native object: " + error.message());
    }
    llvm::FileRemover cleanup(temporary);
    llvm::raw_fd_ostream stream(descriptor, true);
    stream.write(bytes.data(), bytes.size());
    stream.close();
    if (stream.has_error()) {
        const auto error = stream.error();
        stream.clear_error();
        throw std::runtime_error("Cannot write Cat native object: " + error.message());
    }
    if (const auto error = llvm::sys::fs::rename(temporary, output.string())) {
        throw std::runtime_error("Cannot publish Cat native object: " + error.message());
    }
    cleanup.releaseFile();
}

// Write the emitted object to the caller's held staging
// descriptor: truncate and rewrite that exact inode, so no
// name lookup happens at write time at all.
void writeObjectFd(int descriptor, llvm::ArrayRef<char> bytes) {
#if defined(_WIN32)
    if (::_lseek(descriptor, 0, SEEK_SET) < 0 ||
        ::_chsize(descriptor, 0) != 0) {
#else
    if (::lseek(descriptor, 0, SEEK_SET) < 0 ||
        ::ftruncate(descriptor, 0) != 0) {
#endif
        throw std::runtime_error(
            "Cannot stage Cat native object: " +
            std::string(std::strerror(errno)));
    }
    size_t done = 0;
    while (done < bytes.size()) {
#if defined(_WIN32)
        const int written = ::_write(
            descriptor, bytes.data() + done,
            static_cast<unsigned int>(bytes.size() - done));
#else
        const ssize_t written =
            ::write(descriptor, bytes.data() + done, bytes.size() - done);
#endif
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error(
                "Cannot write Cat native object: " +
                std::string(std::strerror(errno)));
        }
        done += static_cast<size_t>(written);
    }
}

void initializeNativeTarget() {
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        if (llvm::InitializeNativeTarget() || llvm::InitializeNativeTargetAsmPrinter()) {
            throw std::runtime_error("Cannot initialize Cat native LLVM target.");
        }
    });
}

struct NativeTarget {
    std::unique_ptr<llvm::TargetMachine> machine;
    llvm::DataLayout layout;
};

NativeTarget createNativeTarget(bool optimize) {
    initializeNativeTarget();
    const llvm::Triple expected{std::string(nativeTargetTriple())};
    const bool linuxElf = expected.isOSLinux() && expected.isOSBinFormatELF();
    const bool windowsCoff =
        expected.isOSWindows() && expected.isOSBinFormatCOFF() &&
        expected.getEnvironment() == llvm::Triple::MSVC;
    if (expected.getArch() != llvm::Triple::x86_64 ||
        (!linuxElf && !windowsCoff)) {
        throw std::runtime_error(
            "Cat LLVM object target must match native Linux x86_64 ELF "
            "or Windows x86_64 COFF (MSVC/UCRT).");
    }
    std::string targetError;
    const auto* target = llvm::TargetRegistry::lookupTarget(expected, targetError);
    if (!target) throw std::runtime_error("Cannot resolve Cat LLVM target: " + targetError);
    llvm::TargetOptions options;
    // Release dead-code elimination at link time: one section per
    // function/global lets LLD --gc-sections drop what the whole
    // program never reaches. This is LLVM/LLD DCE only; Cat's CAT0301
    // dead-code diagnostic has already run in the frontend as a
    // warning (every profile, release included) and does not
    // reject the build. Debug keeps
    // the faithful single-section layout.
    options.FunctionSections = optimize;
    options.DataSections = optimize;
    std::unique_ptr<llvm::TargetMachine> machine(target->createTargetMachine(
        expected, "generic", "", options, llvm::Reloc::PIC_, std::nullopt,
        optimize ? llvm::CodeGenOptLevel::Default : llvm::CodeGenOptLevel::None));
    if (!machine) throw std::runtime_error("Cannot create Cat LLVM TargetMachine.");
    const llvm::DataLayout layout = machine->createDataLayout();
    return {std::move(machine), layout};
}

// Triple/DataLayout validation + verifier, shared by every finish
// path. Returns whether the module already carried a DataLayout.
bool prepareModule(llvm::Module& module, const NativeTarget& target) {
    const llvm::Triple expected{std::string(nativeTargetTriple())};
    if (module.getTargetTriple() != expected) {
        throw std::runtime_error(
            "Cat LLVM object target must match the native host triple '" +
            std::string(nativeTargetTriple()) + "'.");
    }
    const bool hadLayout = !module.getDataLayoutStr().empty();
    if (!target.layout.isLittleEndian() || target.layout.getPointerSizeInBits() != 64 ||
        (hadLayout && module.getDataLayout() != target.layout)) {
        throw std::runtime_error("Cat LLVM object DataLayout is incompatible with its native target.");
    }
    module.setDataLayout(target.layout);
    verify(module);
    return hadLayout;
}

std::string printModule(const llvm::Module& module) {
    std::string ir;
    llvm::raw_string_ostream stream(ir);
    module.print(stream, nullptr);
    stream.flush();
    return ir;
}

void runOptimizationPipeline(llvm::Module& module, llvm::TargetMachine& machine,
                             bool wholeProgram) {
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager callGraph;
    llvm::ModuleAnalysisManager modules;
    llvm::PassBuilder builder(&machine);
    builder.registerModuleAnalyses(modules);
    builder.registerCGSCCAnalyses(callGraph);
    builder.registerFunctionAnalyses(functions);
    builder.registerLoopAnalyses(loops);
    builder.crossRegisterProxies(loops, functions, callGraph, modules);
    llvm::ModulePassManager pipeline;
    if (wholeProgram) {
        // Internalization already ran; globaldce now drops every
        // definition the merged program cannot reach (most of the
        // runtime for a small program) before O2 inlines and
        // specializes what remains across the old object boundary.
        pipeline.addPass(llvm::GlobalDCEPass());
    }
    pipeline.addPass(builder.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O2));
    if (wholeProgram) {
        // Merge identical function bodies the O2 pipeline left
        // behind (monomorphized helpers, closure thunks, drop/show
        // glue). MergeFunctions replaces each merged-away body with
        // a tail-jump thunk at its own address, so function-pointer
        // identity is preserved -- unlike LLD --icf=all, which was
        // measured and rejected for exactly that reason (see
        // claw_backend/optimization/README.md). Measured 25 Dec
        // 2026: a program with 24 identical closure thunks shrank
        // 13.928 -> 11.176 B (-19,8%) with output exact and run
        // time unchanged; hello/loop/Vec/string executables were
        // byte-identical. A merged preserve-list root (main, stack
        // guard) would remain a defined symbol at its own address
        // as such a thunk; the symbol pin and the stack-guard
        // behaviour tests cover that contract.
        pipeline.addPass(llvm::MergeFunctionsPass());
    }
    pipeline.run(module, modules);
    verify(module);
}

// Artifact marker: every object Claw emits carries a
// `.claw.artifact` section holding this exact magic, so the
// driver's implicit-artifact guard can tell a prior Claw
// artifact from a user file that merely starts with a forged
// ELF header (integration batch 30: a 64-byte ET_REL header plus
// sentinel text was accepted as a prior .cat.o and silently
// overwritten). The marker global is linkonce_odr so the
// debug two-object link (program + runtime, each marked)
// deduplicates it instead of multiply-defining it, and it is
// registered in llvm.used so internalize/globaldce and LLD
// --gc-sections keep it in the release executable. It is
// added only on the object-emission path: `claw llvm`
// inspection IR is unchanged. The guard also accepts the
// pre-marker evidence (a `.symtab` FILE symbol named `claw`
// plus a defined `main`) so genuine older artifacts still
// rebuild; a forged header alone proves nothing either way.
constexpr std::string_view kArtifactMarker = "claw-artifact-v1\n";

void addArtifactMarker(llvm::Module& module) {
    if (module.getNamedGlobal("claw.artifact.marker") != nullptr) {
        return;
    }
    llvm::LLVMContext& context = module.getContext();
    auto* type = llvm::ArrayType::get(
        llvm::Type::getInt8Ty(context), kArtifactMarker.size());
    auto* marker = new llvm::GlobalVariable(
        module, type, /*isConstant=*/true,
        llvm::GlobalValue::LinkOnceODRLinkage,
        llvm::ConstantDataArray::getString(context, kArtifactMarker,
                                           /*AddNull=*/false),
        "claw.artifact.marker");
    marker->setSection(".claw.artifact");
    if (module.getTargetTriple().isOSBinFormatCOFF()) {
        // COFF has no linkonce_odr deduplication without a
        // COMDAT: the debug two-object link (program +
        // runtime, each marked) would multiply-define the
        // marker. An any-selection COMDAT named for the
        // marker gives COFF the same dedup ELF gets from
        // linkonce_odr.
        auto* comdat = module.getOrInsertComdat("claw.artifact.marker");
        comdat->setSelectionKind(llvm::Comdat::SelectionKind::Any);
        marker->setComdat(comdat);
    }
    marker->setAlignment(llvm::Align(1));
    marker->setVisibility(llvm::GlobalValue::HiddenVisibility);
    llvm::appendToUsed(module, {marker});
}

llvm::SmallVector<char, 0> emitObjectBytes(llvm::Module& module,
                                           llvm::TargetMachine& machine) {
    addArtifactMarker(module);
    verify(module);
    llvm::SmallVector<char, 0> bytes;
    llvm::raw_svector_ostream stream(bytes);
    llvm::legacy::PassManager passes;
    if (machine.addPassesToEmitFile(passes, stream, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        throw std::runtime_error("Cat LLVM target cannot emit native objects.");
    }
    passes.run(module);
    if (bytes.empty()) throw std::runtime_error("Cat LLVM emitted an empty native object.");
    return bytes;
}

void emitObject(llvm::Module& module, llvm::TargetMachine& machine,
                const std::filesystem::path& output) {
    publishObject(output, emitObjectBytes(module, machine));
}

void emitObjectFd(llvm::Module& module, llvm::TargetMachine& machine,
                  int outputFd) {
    writeObjectFd(outputFd, emitObjectBytes(module, machine));
}

// Whole-program preserve list (audited 25 Dec 2026). Internalizing a
// definition only removes its external visibility; globaldce then
// drops it solely when nothing in the merged module references it.
// What must stay externally visible / rooted:
//
// - `main`: referenced by the CRT startup (scrt1/__libc_start_main),
//   which is not part of the merged module.
// - `claw.runtime.stack_guard.install` and its handler
//   `claw.runtime.internal.stack_guard_handler`: the handler's
//   address escapes to the kernel through sigaction and runs on an
//   alternate signal stack; install is the entry wrapper's root.
//   (The handler is already private linkage; preserving both keeps
//   the root explicit if that ever changes.)
// - Members of `llvm.used` / `llvm.compiler.used`, collected from
//   the merged module, and any `llvm.*` global: compiler-owned
//   roots (constructors lists included) are never internalized.
// - Declarations are not definitions and internalize never touches
//   them: `foreign c` symbols (admission already rejects `main`,
//   `claw*` and `llvm*` linkage names and collisions with Cat
//   symbols), libc calls, `stdout`/`stderr` and
//   `__libc_stack_end` keep resolving at the LLD link exactly as
//   before. Runtime definitions are all `claw.runtime.*`, so a
//   foreign name cannot silently bind to a runtime definition.
// - `share` (LinkageKind::Shared) is workspace-module visibility,
//   not an exported ABI: its symbols are `module::name` with
//   ffiStable=false, every workspace module is already merged into
//   this one LLVM module at LIR, and the product is an executable
//   with no dynamic-loading or exported-Cat-symbol surface.
//   Internalizing shared definitions therefore changes no
//   observable contract; address-taken functions (closure thunks,
//   drop/show helpers) stay live through their uses.
std::unordered_set<std::string> collectUsedNames(const llvm::Module& module) {
    std::unordered_set<std::string> names;
    for (const char* listName : {"llvm.used", "llvm.compiler.used"}) {
        const auto* list = module.getNamedGlobal(listName);
        if (!list || !list->hasInitializer()) continue;
        const auto* array = llvm::dyn_cast<llvm::ConstantArray>(list->getInitializer());
        if (!array) continue;
        for (const llvm::Value* operand : array->operand_values()) {
            if (const auto* value =
                    llvm::dyn_cast<llvm::GlobalValue>(operand->stripPointerCasts())) {
                names.insert(value->getName().str());
            }
        }
    }
    return names;
}

bool preserveWholeProgramSymbol(const llvm::GlobalValue& value,
                                const std::unordered_set<std::string>& usedNames) {
    const llvm::StringRef name = value.getName();
    return name == "main" || name == "claw.runtime.stack_guard.install" ||
           name == "claw.runtime.internal.stack_guard_handler" ||
           name.starts_with("llvm.") || usedNames.contains(name.str());
}

// The release whole-program transform itself, shared verbatim by
// the product finish path and the test-only sanitizer IR path so
// the sanitizer evidence covers the same merged module release
// emits, not a look-alike: link the runtime module into the
// program module, verify, internalize except the preserve list,
// then globaldce + O2 over the merged module (which verifies
// again). Both modules must already be prepared (triple/layout/
// verifier) by the caller.
void applyWholeProgramTransform(llvm::Module& program,
                                std::unique_ptr<llvm::Module> runtime,
                                llvm::TargetMachine& machine) {
    llvm::Linker linker(program);
    if (linker.linkInModule(std::move(runtime))) {
        throw std::runtime_error(
            "Cat whole-program link of program and runtime LLVM modules failed; "
            "no fallback to separate objects was attempted.");
    }
    verify(program);
    const auto usedNames = collectUsedNames(program);
    llvm::internalizeModule(program, [&usedNames](const llvm::GlobalValue& value) {
        return preserveWholeProgramSymbol(value, usedNames);
    });
    runOptimizationPipeline(program, machine, true);
}

} // namespace

void finishNativeModule(
    std::unique_ptr<llvm::Module> module,
    const std::filesystem::path& output,
    bool optimize) {
    const NativeTarget target = createNativeTarget(optimize);
    prepareModule(*module, target);
    if (optimize) {
        runOptimizationPipeline(*module, *target.machine, false);
    }
    emitObject(*module, *target.machine, output);
}

void finishNativeModuleFd(
    std::unique_ptr<llvm::Module> module,
    int outputFd,
    bool optimize) {
    const NativeTarget target = createNativeTarget(optimize);
    prepareModule(*module, target);
    if (optimize) {
        runOptimizationPipeline(*module, *target.machine, false);
    }
    emitObjectFd(*module, *target.machine, outputFd);
}

namespace {

// The one whole-program preparation shared by the release object
// finish, `claw llvm --release` inspection, and (through
// applyWholeProgramTransform) the test-only sanitizer IR, so the
// printed/instrumented IR is exactly the module a release build links: merge the runtime,
// internalize outside the audited preserve list, globaldce + O2,
// verify. Returns the target machine for object emission.
NativeTarget prepareWholeProgramModule(
    std::unique_ptr<llvm::Module>& program,
    std::unique_ptr<llvm::Module> runtime) {
    NativeTarget target = createNativeTarget(true);
    prepareModule(*program, target);
    prepareModule(*runtime, target);
    applyWholeProgramTransform(*program, std::move(runtime), *target.machine);
    return target;
}

} // namespace

void finishWholeProgramModule(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime,
    const std::filesystem::path& output) {
    const NativeTarget target =
        prepareWholeProgramModule(program, std::move(runtime));
    emitObject(*program, *target.machine, output);
}

void finishWholeProgramModuleFd(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime,
    int outputFd) {
    const NativeTarget target =
        prepareWholeProgramModule(program, std::move(runtime));
    emitObjectFd(*program, *target.machine, outputFd);
}

namespace {

// Mark every defined function for ASan instrumentation. The
// stack-guard handler is the one exclusion: it runs in
// async-signal context on an alternate stack (its own frame
// would poison shadow for the alt-stack global), touches only
// kernel siginfo/ucontext and its own globals, and chains
// foreign faults to the previously installed handler -- under
// a sanitizer relink that is ASan's handler, so foreign
// SIGSEGV reporting is preserved, not swallowed.
// The sanitizer helper never trusts a supplied runtime
// definition (integration batch 31 audit): a forged module defining
// `claw.runtime.fake` plus declarations of real runtime
// functions used to be taken for an already-merged
// `claw llvm --release` module, marked as-is, and relinked
// with the declared runtime undefined; a definition reusing
// a real runtime name with a wrong body passed the same way.
// The exact runtime definition set is known -- it is the
// runtime module built beside this call -- so preparation
// is: every runtime-named function/global in the program
// module must be one the runtime actually defines, with the
// exact signature/type; a supplied definition of one is
// stripped back to a declaration and the real runtime is
// merged in its place. Unknown runtime names (defined or
// merely declared, so they would relink undefined) and
// signature mismatches are rejected by name. Legit inputs
// stay exact: `claw llvm` program IR merely declares known
// runtime functions and merges as before; `claw llvm
// --release` IR has its surviving runtime definitions
// (stack-guard install/handler after globaldce) replaced by
// the identical real ones and the whole-program transform
// re-run, which is idempotent -- feeding sanitizer output
// back through strips and re-merges the same way. Private
// runtime-named globals are data the merged module carries
// (`.claw.runtime.str.*` constants the optimizer inlined
// references to, the stack-guard alt stack): they cannot
// shadow a runtime definition, so they stay; the runtime's
// own private copies merge beside them and globaldce drops
// the unused ones.
bool isRuntimeName(llvm::StringRef name) {
    return name.starts_with("claw.runtime.") ||
           name.starts_with(".claw.runtime.");
}

[[noreturn]] void rejectSanitizerIr(const std::string& message) {
    throw std::runtime_error("Cat sanitizer IR: " + message);
}

void prepareSanitizerProgram(llvm::Module& program,
                             llvm::Module& runtime) {
    std::unordered_map<std::string, llvm::Function*> runtimeFunctions;
    for (llvm::Function& function : runtime) {
        if (!function.isDeclaration()) {
            runtimeFunctions.emplace(function.getName().str(),
                                     &function);
        }
    }
    std::unordered_map<std::string, llvm::GlobalVariable*>
        runtimeGlobals;
    for (llvm::GlobalVariable& global : runtime.globals()) {
        if (global.hasInitializer()) {
            runtimeGlobals.emplace(global.getName().str(), &global);
        }
    }
    for (const llvm::GlobalAlias& alias : program.aliases()) {
        if (isRuntimeName(alias.getName())) {
            rejectSanitizerIr(
                "the program module defines the alias '" +
                alias.getName().str() +
                "', which reuses a Claw runtime name; the "
                "sanitizer helper merges the real runtime and "
                "cannot take a supplied runtime definition. "
                "Feed it IR from `claw llvm` or "
                "`claw llvm --release`.");
        }
    }
    // Runtime definitions the program references as
    // declarations (originally, or after stripping below)
    // must bind at merge time even when the runtime defines
    // them private/internal (the stack-guard handler is
    // private): externalize exactly those in the runtime
    // module we built. Whole-program internalize puts back
    // everything outside the preserve list.
    std::unordered_set<std::string> referencedRuntime;
    for (llvm::Function& function : program) {
        const llvm::StringRef name = function.getName();
        if (!isRuntimeName(name)) {
            continue;
        }
        const auto found = runtimeFunctions.find(name.str());
        if (found == runtimeFunctions.end()) {
            rejectSanitizerIr(
                "the program module " +
                std::string(function.isDeclaration()
                                ? "declares"
                                : "defines") +
                " '" + name.str() +
                "', which the Claw runtime does not define, so "
                "the merged sanitizer module would relink with "
                "it undefined. Feed the helper IR from "
                "`claw llvm` or `claw llvm --release`; a "
                "runtime name cannot be supplied by the "
                "program module.");
        }
        llvm::Function& real = *found->second;
        if (function.getFunctionType() != real.getFunctionType() ||
            function.getCallingConv() != real.getCallingConv()) {
            rejectSanitizerIr(
                "the program module's '" + name.str() +
                "' does not have the Claw runtime's signature "
                "for that name, so it is not the runtime "
                "definition it claims to be. Feed the helper "
                "IR from `claw llvm` or `claw llvm --release`.");
        }
        if (!function.isDeclaration()) {
            function.deleteBody();
            if (function.hasPersonalityFn()) {
                function.setPersonalityFn(nullptr);
            }
            function.setLinkage(
                llvm::GlobalValue::ExternalLinkage);
            function.setVisibility(
                llvm::GlobalValue::DefaultVisibility);
            function.setUnnamedAddr(
                llvm::GlobalValue::UnnamedAddr::None);
        }
        referencedRuntime.insert(name.str());
    }
    for (llvm::GlobalVariable& global : program.globals()) {
        const llvm::StringRef name = global.getName();
        if (!isRuntimeName(name) ||
            global.hasPrivateLinkage()) {
            continue;
        }
        const auto found = runtimeGlobals.find(name.str());
        if (found == runtimeGlobals.end()) {
            rejectSanitizerIr(
                "the program module " +
                std::string(global.hasInitializer() ? "defines"
                                                    : "declares") +
                " the global '" + name.str() +
                "', which the Claw runtime does not define, so "
                "the merged sanitizer module would relink with "
                "it undefined. Feed the helper IR from "
                "`claw llvm` or `claw llvm --release`.");
        }
        llvm::GlobalVariable& real = *found->second;
        if (global.getValueType() != real.getValueType()) {
            rejectSanitizerIr(
                "the program module's global '" + name.str() +
                "' does not have the Claw runtime's type for "
                "that name, so it is not the runtime definition "
                "it claims to be. Feed the helper IR from "
                "`claw llvm` or `claw llvm --release`.");
        }
        if (global.hasInitializer()) {
            global.setInitializer(nullptr);
        }
        global.setLinkage(llvm::GlobalValue::ExternalLinkage);
        global.setVisibility(llvm::GlobalValue::DefaultVisibility);
        global.setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::None);
        global.setConstant(real.isConstant());
        referencedRuntime.insert(name.str());
    }
    for (const std::string& name : referencedRuntime) {
        if (const auto found = runtimeFunctions.find(name);
            found != runtimeFunctions.end() &&
            (found->second->hasPrivateLinkage() ||
             found->second->hasInternalLinkage())) {
            found->second->setLinkage(
                llvm::GlobalValue::ExternalLinkage);
        }
        if (const auto found = runtimeGlobals.find(name);
            found != runtimeGlobals.end() &&
            (found->second->hasPrivateLinkage() ||
             found->second->hasInternalLinkage())) {
            found->second->setLinkage(
                llvm::GlobalValue::ExternalLinkage);
        }
    }
}

// Any other defined-symbol overlap between program and
// runtime modules is a genuine collision (a foreign symbol
// reusing a runtime name, say): name it clearly instead of
// surfacing LLVM's raw multiply-defined linker error.
void rejectDefinedSymbolOverlap(const llvm::Module& program,
                                const llvm::Module& runtime) {
    std::unordered_set<std::string> runtimeDefined;
    for (const llvm::Function& function : runtime) {
        if (!function.isDeclaration()) {
            runtimeDefined.insert(function.getName().str());
        }
    }
    for (const llvm::GlobalVariable& global : runtime.globals()) {
        if (global.hasInitializer()) {
            runtimeDefined.insert(global.getName().str());
        }
    }
    const auto check = [&runtimeDefined](llvm::StringRef name) {
        if (runtimeDefined.contains(name.str())) {
            throw std::runtime_error(
                "Cat sanitizer IR: the program module already "
                "defines '" +
                name.str() +
                "', which the Claw runtime also defines, so the "
                "two cannot be merged into one sanitizer module. "
                "Rename the colliding foreign symbol; runtime "
                "definitions come from the real runtime, never "
                "from the program module.");
        }
    };
    // Private definitions cannot collide at merge time (the
    // linker renames them); the merged module's private
    // runtime data (stack-guard alt stack, string constants)
    // is exactly that case.
    for (const llvm::Function& function : program) {
        if (!function.isDeclaration() &&
            !function.hasPrivateLinkage()) {
            check(function.getName());
        }
    }
    for (const llvm::GlobalVariable& global : program.globals()) {
        if (global.hasInitializer() &&
            !global.hasPrivateLinkage()) {
            check(global.getName());
        }
    }
}

// The stack-guard handler was externalized in the runtime
// module only so a stripped declaration in the program
// module binds to the real definition at merge time (see
// prepareSanitizerProgram). Once merged it is module-local
// again, exactly as the runtime defines it: private, its
// address escaping only through sigaction at run time.
void restoreStackGuardHandlerLinkage(llvm::Module& module) {
    if (llvm::Function* handler = module.getFunction(
            "claw.runtime.internal.stack_guard_handler");
        handler != nullptr && !handler->isDeclaration()) {
        handler->setLinkage(llvm::GlobalValue::PrivateLinkage);
    }
}

void markSanitizeAddress(llvm::Module& module) {
    for (llvm::Function& function : module) {
        if (function.isDeclaration()) continue;
        if (function.getName() ==
            "claw.runtime.internal.stack_guard_handler") {
            continue;
        }
        function.removeFnAttr(llvm::Attribute::DisableSanitizerInstrumentation);
        function.addFnAttr(llvm::Attribute::SanitizeAddress);
    }
}

} // namespace

std::string emitWholeProgramSanitizerIr(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime) {
    const NativeTarget target = createNativeTarget(true);
    prepareModule(*program, target);
    prepareModule(*runtime, target);
    // Supplied runtime definitions are stripped and the real
    // runtime merged (see prepareSanitizerProgram), so
    // `claw llvm --release` IR and `claw llvm` IR take the
    // same exact path and the output's runtime definitions
    // are precisely the runtime's own.
    prepareSanitizerProgram(*program, *runtime);
    rejectDefinedSymbolOverlap(*program, *runtime);
    applyWholeProgramTransform(*program, std::move(runtime), *target.machine);
    restoreStackGuardHandlerLinkage(*program);
    markSanitizeAddress(*program);
    verify(*program);
    return printModule(*program);
}

std::string emitSanitizerLibraryIr(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime) {
    const NativeTarget target = createNativeTarget(true);
    prepareModule(*program, target);
    prepareModule(*runtime, target);
    // Same supplied-runtime stripping as the whole-program
    // form (see prepareSanitizerProgram): an already-merged
    // module gets the real runtime re-merged, never its own
    // supplied definitions trusted.
    prepareSanitizerProgram(*program, *runtime);
    rejectDefinedSymbolOverlap(*program, *runtime);
    // Library form of the same combined-module evidence: merge
    // program+runtime into one module and mark it, but do NOT
    // internalize/globaldce/optimize -- a library module has no
    // `main`, and its `share` exports are the harness's entry
    // points, so the whole-program transform would delete exactly
    // what the harness calls. Export visibility is preserved
    // verbatim; only the merge + attribute marking is shared.
    llvm::Linker linker(*program);
    if (linker.linkInModule(std::move(runtime))) {
        throw std::runtime_error(
            "Cat sanitizer library link of program and runtime LLVM "
            "modules failed; no fallback to separate objects was "
            "attempted.");
    }
    verify(*program);
    restoreStackGuardHandlerLinkage(*program);
    markSanitizeAddress(*program);
    verify(*program);
    return printModule(*program);
}

std::string printVerifiedNativeModule(std::unique_ptr<llvm::Module> module) {
    const NativeTarget target = createNativeTarget(false);
    prepareModule(*module, target);
    return printModule(*module);
}

std::string printWholeProgramModule(
    std::unique_ptr<llvm::Module> program,
    std::unique_ptr<llvm::Module> runtime) {
    (void)prepareWholeProgramModule(program, std::move(runtime));
    return printModule(*program);
}

} // namespace claw::codegen
