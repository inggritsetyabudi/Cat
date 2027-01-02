// Windows product link shim: lldCOFF references LLVM's
// WindowsManifestMerger, whose real implementation needs
// libxml2 -- an archive the official LLVM Windows package
// names (xml2s.lib) but does not ship, and whose MSYS2 form
// drags in msvcrt.dll imports that duplicate UCRT symbols.
// Cat never merges manifests: coff_linker passes no
// /MANIFEST options, so the merger is never exercised.
// isAvailable() therefore honestly reports false (LLD then
// refuses manifest merging by name if ever asked), and the
// remaining definitions exist only to satisfy the linker.
#if defined(_WIN32)

#include "llvm/Support/Error.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/WindowsManifest/WindowsManifestMerger.h"

namespace llvm::windows_manifest {

bool isAvailable() { return false; }

char WindowsManifestError::ID = 0;

WindowsManifestError::WindowsManifestError(const Twine& Msg)
    : Msg(Msg.str()) {}

void WindowsManifestError::log(raw_ostream& OS) const { OS << Msg; }

class WindowsManifestMerger::WindowsManifestMergerImpl {};

WindowsManifestMerger::WindowsManifestMerger() = default;
WindowsManifestMerger::~WindowsManifestMerger() = default;

Error WindowsManifestMerger::merge(MemoryBufferRef) {
    return make_error<WindowsManifestError>(
        "manifest merging is not available in this Claw build "
        "(no libxml2); Cat links without a manifest");
}

std::unique_ptr<MemoryBuffer> WindowsManifestMerger::getMergedManifest() {
    return nullptr;
}

} // namespace llvm::windows_manifest

#endif
