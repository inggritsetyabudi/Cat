#include "claw_backend/linker/coff_linker.h"

#include "claw_backend/linker/link_library_name.h"

#include "lld/Common/Driver.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

LLD_HAS_DRIVER(coff)

namespace claw::native::link {
namespace {

std::vector<std::filesystem::path> splitLibEnv() {
    std::vector<std::filesystem::path> dirs;
    const char* lib = std::getenv("LIB");
    if (lib == nullptr) return dirs;
    std::string value(lib);
    size_t begin = 0;
    while (begin <= value.size()) {
        const size_t end = value.find(';', begin);
        std::string part = value.substr(
            begin, end == std::string::npos ? std::string::npos : end - begin);
        if (!part.empty()) dirs.emplace_back(part);
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return dirs;
}

void addSubdirs(std::vector<std::filesystem::path>& dirs,
                const std::filesystem::path& root,
                const std::filesystem::path& suffix) {
    std::error_code error;
    if (!std::filesystem::is_directory(root, error)) return;
    std::vector<std::filesystem::path> found;
    for (const auto& entry :
         std::filesystem::directory_iterator(root, error)) {
        if (entry.is_directory(error)) {
            found.push_back(entry.path() / suffix);
        }
    }
    // Newest version directory last in lexical order wins by
    // being searched first.
    std::sort(found.begin(), found.end());
    dirs.insert(dirs.end(), found.rbegin(), found.rend());
}

// Every directory that may hold the MSVC/SDK libraries, in
// search order: vcvars environment first, then the standard
// install roots (Visual Studio 2022, Windows Kits 10).
std::vector<std::filesystem::path> crtSearchDirs() {
    std::vector<std::filesystem::path> dirs = splitLibEnv();
    if (const char* vc = std::getenv("VCToolsInstallDir")) {
        dirs.emplace_back(std::filesystem::path(vc) / "lib" / "x64");
    }
    if (const char* sdk = std::getenv("WindowsSdkDir")) {
        if (const char* version = std::getenv("WindowsSDKVersion")) {
            std::string v(version);
            if (!v.empty() && v.back() == '\\') v.pop_back();
            dirs.emplace_back(std::filesystem::path(sdk) / "Lib" / v /
                              "um" / "x64");
            dirs.emplace_back(std::filesystem::path(sdk) / "Lib" / v /
                              "ucrt" / "x64");
        }
    }
    for (const char* edition : {"Community", "Professional", "Enterprise",
                                "BuildTools"}) {
        addSubdirs(dirs,
                   std::filesystem::path(
                       "C:\\Program Files\\Microsoft Visual Studio\\2022") /
                       edition / "VC" / "Tools" / "MSVC",
                   std::filesystem::path("lib") / "x64");
    }
    addSubdirs(dirs,
               "C:\\Program Files (x86)\\Windows Kits\\10\\Lib",
               std::filesystem::path("um") / "x64");
    addSubdirs(dirs,
               "C:\\Program Files (x86)\\Windows Kits\\10\\Lib",
               std::filesystem::path("ucrt") / "x64");
    return dirs;
}

std::filesystem::path findLibrary(
    const std::vector<std::filesystem::path>& dirs, const char* name,
    std::vector<std::string>& missing) {
    std::error_code error;
    for (const auto& dir : dirs) {
        const auto candidate = dir / name;
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    missing.emplace_back(name);
    return {};
}

} // namespace

void linkCoffExecutable(const std::filesystem::path& catObject,
                        const std::optional<std::filesystem::path>& runtimeObject,
                        const std::filesystem::path& stagingOutput,
                        bool release,
                        const std::vector<std::string>& linkLibraries) {
    for (const std::string& library : linkLibraries) {
        if (!isValidLinkLibraryName(library)) {
            throw std::runtime_error(
                "Refusing to link invalid library name '" + library +
                "' from [link] libraries: a library entry is a bare "
                "name like \"ws2_32\", never a flag, a path, or a "
                "name with metacharacters.");
        }
    }
    const auto dirs = crtSearchDirs();
    std::vector<std::string> missing;
    std::vector<std::filesystem::path> crtLibs;
    // shell32.lib: CommandLineToArgvW, the wide argv capture
    // behind std.process UTF-8 arguments.
    for (const char* name : {"libcmt.lib", "libvcruntime.lib",
                             "libucrt.lib", "kernel32.lib", "shell32.lib"}) {
        const auto found = findLibrary(dirs, name, missing);
        if (!found.empty()) crtLibs.push_back(found);
    }
    if (!missing.empty()) {
        std::string message =
            "Cat Windows link cannot find the MSVC/UCRT libraries:";
        for (const auto& name : missing) message += " " + name;
        message +=
            ". Install Visual Studio 2022 (MSVC x64 tools) and the "
            "Windows 10/11 SDK, or run claw from a vcvars x64 "
            "environment (VCToolsInstallDir/WindowsSdkDir/LIB). "
            "Searched:";
        for (const auto& dir : dirs) message += "\n  " + dir.string();
        message += "\nNo fallback to an external linker was attempted.";
        throw std::runtime_error(message);
    }

    std::vector<std::string> args = {
        "lld-link",
        "/OUT:" + stagingOutput.string(),
        "/SUBSYSTEM:CONSOLE",
        "/MACHINE:X64",
        "/DEBUG:NONE",
        // The artifact marker section must survive the link:
        // /OPT:REF keeps llvm.used roots, and the marker is
        // one (see addArtifactMarker in native_object.cpp).
    };
    if (release) {
        args.push_back("/OPT:REF");
    }
    for (const auto& dir : dirs) {
        args.push_back("/LIBPATH:" + dir.string());
    }
    args.push_back(catObject.string());
    if (runtimeObject.has_value()) {
        args.push_back(runtimeObject->string());
    }
    for (const std::string& library : linkLibraries) {
        // Bare-name mapping, Windows form: a name resolves to
        // <name>.lib in the MSVC/SDK search directories above
        // (ws2_32 -> ws2_32.lib -> WS2_32.dll import, winmm,
        // kernel32 likewise). The one exception is "m": the
        // POSIX libm has no m.lib because its functions live
        // in the UCRT, which is already on this link line
        // (libucrt.lib), so the entry maps onto it and adds
        // nothing. That keeps one claw.toml with
        // libraries = ["m"] building on both targets; a
        // genuinely missing library still fails by name in
        // LLD ("could not open '<name>.lib'").
        if (library == "m") continue;
        args.push_back(library + ".lib");
    }
    for (const auto& lib : crtLibs) {
        args.push_back(lib.string());
    }

    std::vector<const char*> argv;
    argv.reserve(args.size());
    for (const auto& arg : args) argv.push_back(arg.c_str());
    std::string stdoutText;
    std::string stderrText;
    llvm::raw_string_ostream stdoutStream(stdoutText);
    llvm::raw_string_ostream stderrStream(stderrText);
    const lld::DriverDef drivers[] = {{lld::WinLink, &lld::coff::link}};
    const lld::Result result =
        lld::lldMain(argv, stdoutStream, stderrStream, drivers);
    stdoutStream.flush();
    stderrStream.flush();
    if (result.retCode != 0) {
        std::string message = "Cat LLD COFF link failed (lld::lldMain "
                              "returned " +
                              std::to_string(result.retCode) +
                              "); no fallback to an external linker "
                              "was attempted.";
        if (!stderrText.empty()) message += "\n" + stderrText;
        if (!stdoutText.empty()) message += "\n" + stdoutText;
        throw std::runtime_error(message);
    }
}

} // namespace claw::native::link
