// X86-only target registration stubs for the pinned LLVM 23.1.3 SDK.
//
// Cat only emits x86_64 ELF. The LLD ELF driver nevertheless calls
// LLVMInitialize<Arch>* for every architecture from InitializeAllTargets,
// which would drag all 97 non-X86 backend archives into claw (+87 MB
// measured). These empty definitions satisfy the driver references for
// the exact SDK version pinned in NativeObject.cmake; the real X86
// initializers come from libLLVMX86*. Non-X86 targets therefore stay
// unregistered and LLD rejects such input as an unknown target instead
// of linking it. If a future SDK changes this list, the link fails
// loudly on the missing symbol rather than silently growing claw.
extern "C" {
void LLVMInitializeAArch64AsmParser() {}
void LLVMInitializeAArch64AsmPrinter() {}
void LLVMInitializeAArch64Target() {}
void LLVMInitializeAArch64TargetInfo() {}
void LLVMInitializeAArch64TargetMC() {}
void LLVMInitializeAMDGPUAsmParser() {}
void LLVMInitializeAMDGPUAsmPrinter() {}
void LLVMInitializeAMDGPUTarget() {}
void LLVMInitializeAMDGPUTargetInfo() {}
void LLVMInitializeAMDGPUTargetMC() {}
void LLVMInitializeARMAsmParser() {}
void LLVMInitializeARMAsmPrinter() {}
void LLVMInitializeARMTarget() {}
void LLVMInitializeARMTargetInfo() {}
void LLVMInitializeARMTargetMC() {}
void LLVMInitializeAVRAsmParser() {}
void LLVMInitializeAVRAsmPrinter() {}
void LLVMInitializeAVRTarget() {}
void LLVMInitializeAVRTargetInfo() {}
void LLVMInitializeAVRTargetMC() {}
void LLVMInitializeBPFAsmParser() {}
void LLVMInitializeBPFAsmPrinter() {}
void LLVMInitializeBPFTarget() {}
void LLVMInitializeBPFTargetInfo() {}
void LLVMInitializeBPFTargetMC() {}
void LLVMInitializeHexagonAsmParser() {}
void LLVMInitializeHexagonAsmPrinter() {}
void LLVMInitializeHexagonTarget() {}
void LLVMInitializeHexagonTargetInfo() {}
void LLVMInitializeHexagonTargetMC() {}
void LLVMInitializeLanaiAsmParser() {}
void LLVMInitializeLanaiAsmPrinter() {}
void LLVMInitializeLanaiTarget() {}
void LLVMInitializeLanaiTargetInfo() {}
void LLVMInitializeLanaiTargetMC() {}
void LLVMInitializeLoongArchAsmParser() {}
void LLVMInitializeLoongArchAsmPrinter() {}
void LLVMInitializeLoongArchTarget() {}
void LLVMInitializeLoongArchTargetInfo() {}
void LLVMInitializeLoongArchTargetMC() {}
void LLVMInitializeMSP430AsmParser() {}
void LLVMInitializeMSP430AsmPrinter() {}
void LLVMInitializeMSP430Target() {}
void LLVMInitializeMSP430TargetInfo() {}
void LLVMInitializeMSP430TargetMC() {}
void LLVMInitializeMipsAsmParser() {}
void LLVMInitializeMipsAsmPrinter() {}
void LLVMInitializeMipsTarget() {}
void LLVMInitializeMipsTargetInfo() {}
void LLVMInitializeMipsTargetMC() {}
void LLVMInitializeNVPTXAsmPrinter() {}
void LLVMInitializeNVPTXTarget() {}
void LLVMInitializeNVPTXTargetInfo() {}
void LLVMInitializeNVPTXTargetMC() {}
void LLVMInitializePowerPCAsmParser() {}
void LLVMInitializePowerPCAsmPrinter() {}
void LLVMInitializePowerPCTarget() {}
void LLVMInitializePowerPCTargetInfo() {}
void LLVMInitializePowerPCTargetMC() {}
void LLVMInitializeRISCVAsmParser() {}
void LLVMInitializeRISCVAsmPrinter() {}
void LLVMInitializeRISCVTarget() {}
void LLVMInitializeRISCVTargetInfo() {}
void LLVMInitializeRISCVTargetMC() {}
void LLVMInitializeSPIRVAsmPrinter() {}
void LLVMInitializeSPIRVTarget() {}
void LLVMInitializeSPIRVTargetInfo() {}
void LLVMInitializeSPIRVTargetMC() {}
void LLVMInitializeSparcAsmParser() {}
void LLVMInitializeSparcAsmPrinter() {}
void LLVMInitializeSparcTarget() {}
void LLVMInitializeSparcTargetInfo() {}
void LLVMInitializeSparcTargetMC() {}
void LLVMInitializeSystemZAsmParser() {}
void LLVMInitializeSystemZAsmPrinter() {}
void LLVMInitializeSystemZTarget() {}
void LLVMInitializeSystemZTargetInfo() {}
void LLVMInitializeSystemZTargetMC() {}
void LLVMInitializeVEAsmParser() {}
void LLVMInitializeVEAsmPrinter() {}
void LLVMInitializeVETarget() {}
void LLVMInitializeVETargetInfo() {}
void LLVMInitializeVETargetMC() {}
void LLVMInitializeWebAssemblyAsmParser() {}
void LLVMInitializeWebAssemblyAsmPrinter() {}
void LLVMInitializeWebAssemblyTarget() {}
void LLVMInitializeWebAssemblyTargetInfo() {}
void LLVMInitializeWebAssemblyTargetMC() {}
void LLVMInitializeXCoreAsmPrinter() {}
void LLVMInitializeXCoreTarget() {}
void LLVMInitializeXCoreTargetInfo() {}
void LLVMInitializeXCoreTargetMC() {}
} // extern "C"
