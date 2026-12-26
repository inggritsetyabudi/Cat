#include "claw_backend/linker/elf_linker.h"

#include "claw_backend/linker/crt_discovery.h"
#include "claw_backend/linker/link_library_name.h"

#include "lld/Common/Driver.h"
#include "llvm/Support/raw_ostream.h"

#include <stdexcept>
#include <string>
#include <vector>

LLD_HAS_DRIVER(elf)

namespace claw::native::link {

void linkElfExecutable(const std::filesystem::path& catObject,
                       const std::optional<std::filesystem::path>& runtimeObject,
                       const std::filesystem::path& stagingOutput,
                       bool garbageCollectSections,
                       const std::vector<std::string>& linkLibraries) {
    // Defense in depth: the claw.toml parser already validated
    // every name, but the linker never trusts its caller with
    // the link line. An invalid name is refused before LLD
    // runs, so no flag, path or metacharacter can be smuggled
    // through a library entry.
    for (const std::string& library : linkLibraries) {
        if (!isValidLinkLibraryName(library)) {
            throw std::runtime_error(
                "Refusing to link invalid library name '" + library +
                "' from [link] libraries: a library entry is a bare "
                "name like \"m\" or \"pthread\", never a flag "
                "(-l/-L/--...), a path, or a name with "
                "metacharacters.");
        }
    }
    const ElfCrtLayout crt = discoverElfCrtLayout();

    // Argument order mirrors the link line the clang driver produced for
    // this target (audited 12 Dec 2026), so startup, PIE, build-id,
    // eh-frame and library resolution keep their proven semantics while
    // Cat, not clang, owns the invocation.
    std::vector<std::string> args = {
        "ld.lld",
        // Full RELRO: -z relro alone leaves the GOT writable for
        // lazy PLT binding; -z now resolves every dynamic symbol at
        // startup and the whole RELRO segment (GOT included) is
        // mapped read-only. No reachable foreign symbol can depend
        // on lazy binding here: LLD already rejects an undefined
        // foreign symbol at link time (measured 25 Dec 2026), so
        // existence is proven against the linked libc before the
        // program ever runs. Cost measured the same day: +16 B on
        // hello/loop/Vec/string executables, startup/run CPU
        // unchanged within noise, BIND_NOW + FLAGS_1 NOW present.
        "-z", "relro",
        "-z", "now",
        "--hash-style=gnu",
        "--build-id",
        "--eh-frame-hdr",
        "-m", "elf_x86_64",
        "-pie",
        "--dynamic-linker", crt.dynamicLinker.string(),
        "-o", stagingOutput.string(),
        crt.scrt1.string(),
        crt.crti.string(),
        crt.crtbeginS.string(),
    };
    if (garbageCollectSections) {
        // Release only, paired with LLVM function/data sections in
        // the whole-program object: sections nothing reaches (for
        // example an out-of-line copy the inliner made dead) are
        // dropped by the linker. Entry/init/fini and referenced
        // sections remain roots.
        args.push_back("--gc-sections");
    }
    for (const auto& dir : crt.libraryDirs) {
        args.push_back("-L" + dir.string());
    }
    args.push_back(catObject.string());
    if (runtimeObject.has_value()) {
        args.push_back(runtimeObject->string());
    }
    // `[link] libraries` in written order (duplicates already
    // removed by the config parser): after the program and
    // runtime objects so their undefined symbols resolve here,
    // before libc so a library may itself depend on libc.
    for (const std::string& library : linkLibraries) {
        args.push_back("-l" + library);
    }
    for (const char* arg : {"-lgcc", "--as-needed", "-lgcc_s", "--no-as-needed",
                            "-lc", "-lgcc", "--as-needed", "-lgcc_s",
                            "--no-as-needed"}) {
        args.emplace_back(arg);
    }
    args.push_back(crt.crtendS.string());
    args.push_back(crt.crtn.string());

    std::vector<const char*> argv;
    argv.reserve(args.size());
    for (const auto& arg : args) {
        argv.push_back(arg.c_str());
    }
    std::string stdoutText;
    std::string stderrText;
    llvm::raw_string_ostream stdoutStream(stdoutText);
    llvm::raw_string_ostream stderrStream(stderrText);
    const lld::DriverDef drivers[] = {{lld::Gnu, &lld::elf::link}};
    const lld::Result result = lld::lldMain(argv, stdoutStream, stderrStream, drivers);
    stdoutStream.flush();
    stderrStream.flush();

    if (result.retCode != 0) {
        std::string message = "Cat LLD link failed (lld::lldMain returned " +
                              std::to_string(result.retCode) +
                              "); no fallback to an external linker was attempted.";
        if (!stderrText.empty()) {
            message += "\n" + stderrText;
        }
        if (!stdoutText.empty()) {
            message += "\n" + stdoutText;
        }
        throw std::runtime_error(message);
    }
    // result.canRunAgain only says LLD state cannot be reused for a
    // second in-process link; it does not invalidate this link's
    // output. Cat links exactly once per build invocation, so the
    // successful output stands.
}

} // namespace claw::native::link
