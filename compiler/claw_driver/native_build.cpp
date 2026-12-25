#include "claw_driver/native_build.h"

#include "claw_backend/codegen/llvm.h"
#include "claw_frontend/ast/ast.h"
#include "claw_ir/lir/lir.h"
#if defined(CLAW_ENABLE_LLVM_OBJECT)
#include "claw_backend/codegen/llvm_direct.h"
#include "claw_backend/linker/elf_linker.h"
#include "claw_native/src/runtime_object.h"
#endif

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <atomic>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <system_error>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include "claw_driver/windows_argv.h"
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace {

std::string sanitizeStem(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        } else if (out.empty() || out.back() != '_') {
            out.push_back('_');
        }
    }
    return out.empty() ? std::string("main") : out;
}

// A staging file created exclusively (O_CREAT|O_EXCL) under a random
// name in the output directory. Predictable staging names let a
// pre-existing user file be deleted, concurrent builds clobber each
// other, and a planted symlink be followed by the linker; a unique
// placeholder we own closes all three. Cleanup removes only the path
// this object created.
class UniqueStagingFile {
public:
    static UniqueStagingFile create(const std::filesystem::path& directory,
                                    const std::string& stem,
                                    const std::string& suffix) {
        static std::atomic<unsigned long long> counter{0};
        std::random_device random;
        const unsigned long long seed =
            (static_cast<unsigned long long>(random()) << 32) | random();
#if defined(_WIN32)
        const int pid = _getpid();
#else
        const int pid = static_cast<int>(getpid());
#endif
        for (int attempt = 0; attempt < 256; ++attempt) {
            const std::string name = stem + "-" + std::to_string(pid) + "-" +
                std::to_string(seed) + "-" +
                std::to_string(counter.fetch_add(1)) + suffix;
            const std::filesystem::path candidate = directory / name;
#if defined(_WIN32)
            const int descriptor = _wopen(candidate.wstring().c_str(),
                                          _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                                          _S_IREAD | _S_IWRITE);
#else
            const int descriptor = ::open(candidate.c_str(),
                                          O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
#endif
            if (descriptor >= 0) {
#if defined(_WIN32)
                _close(descriptor);
#else
                ::close(descriptor);
#endif
                return UniqueStagingFile(candidate);
            }
            if (errno != EEXIST) {
                throw std::runtime_error(
                    "Unable to create staging file in '" + directory.string() +
                    "' (" + std::strerror(errno) + ").");
            }
        }
        throw std::runtime_error(
            "Unable to allocate a unique staging file in '" + directory.string() + "'.");
    }

    UniqueStagingFile(const UniqueStagingFile&) = delete;
    UniqueStagingFile& operator=(const UniqueStagingFile&) = delete;
    UniqueStagingFile(UniqueStagingFile&& other) noexcept
        : path_(std::move(other.path_)), owned_(other.owned_) {
        other.owned_ = false;
    }

    ~UniqueStagingFile() {
        if (owned_) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }

    const std::filesystem::path& path() const noexcept { return path_; }
    void release() noexcept { owned_ = false; }

private:
    explicit UniqueStagingFile(std::filesystem::path path) : path_(std::move(path)) {}
    std::filesystem::path path_;
    bool owned_ = true;
};

// Publish a staging file over its destination by rename. The rename
// replaces a symlinked destination itself (never writes through it)
// and breaks hardlinks instead of mutating every linked name; the
// prior regular file's permission bits are preserved so a 0600
// executable is not widened to the linker's default.
void publishStagingFile(const std::filesystem::path& staging,
                        const std::filesystem::path& destination,
                        bool executable) {
    std::error_code error;
    const auto prior = std::filesystem::symlink_status(destination, error);
    std::filesystem::perms mode = executable
        ? (std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
           std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
           std::filesystem::perms::others_exec)
        : (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
           std::filesystem::perms::group_read | std::filesystem::perms::others_read);
    if (!error && prior.type() == std::filesystem::file_type::regular) {
        mode = prior.permissions() & std::filesystem::perms::mask;
        if (executable && (mode & std::filesystem::perms::owner_exec) ==
                              std::filesystem::perms::none) {
            mode |= std::filesystem::perms::owner_exec;
        }
    }
    std::filesystem::permissions(staging, mode, error);
    if (error) {
        throw std::runtime_error("Unable to set permissions on staging file '" +
                                 staging.string() + "' (" + error.message() + ").");
    }
#if defined(_WIN32)
    if (MoveFileExW(staging.wstring().c_str(), destination.wstring().c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        throw std::runtime_error("Unable to publish '" + destination.string() +
                                 "' (MoveFileEx failed).");
    }
#else
    std::filesystem::rename(staging, destination, error);
    if (error) {
        throw std::runtime_error("Unable to publish '" + destination.string() +
                                 "' (" + error.message() + ").");
    }
#endif
}

// Artifact destination guard. A build publishes exactly two
// destinations: the executable and its implicit <output>.cat.o
// object. Staging/temp files beside them are created O_EXCL under
// random names (UniqueStagingFile above, createUniqueFile in
// publishObject), so they can never name an existing source or user
// file. The two destinations are guarded before anything is
// written:
//   - never the same file as a loaded source module, the input, or
//     the project manifest (canonical path, symlink, and hardlink
//     spellings all resolve through equivalent()/weakly_canonical);
//   - never a symlink (replacing it would destroy the link itself)
//     or a non-regular file;
//   - an implicit destination (the .cat.o always; the executable
//     when its path is the default) that already exists must look
//     like a prior build artifact -- an ELF64 x86-64 relocatable
//     object for .cat.o, an ELF64 x86-64 executable/shared object
//     for the default output -- or the build refuses instead of
//     silently clobbering a user file it was never told to write.
// An explicitly named output path is the user's own instruction to
// replace that file, so its prior contents are not second-guessed.
bool sameFilePath(const std::filesystem::path& a,
                  const std::filesystem::path& b) {
    std::error_code error;
    if (std::filesystem::equivalent(a, b, error) && !error) return true;
    error.clear();
    return std::filesystem::weakly_canonical(
               std::filesystem::absolute(a, error)) ==
           std::filesystem::weakly_canonical(
               std::filesystem::absolute(b, error));
}

bool looksLikePriorArtifact(const std::filesystem::path& path,
                            bool relocatableObject) {
    std::ifstream in(path, std::ios::binary);
    std::array<unsigned char, 20> header{};
    if (!in.read(reinterpret_cast<char*>(header.data()),
                 static_cast<std::streamsize>(header.size()))) {
        return false;
    }
    if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' ||
        header[3] != 'F' || header[4] != 2 /* ELFCLASS64 */ ||
        header[5] != 1 /* ELFDATA2LSB */) {
        return false;
    }
    const unsigned type = header[16] | (header[17] << 8);
    const unsigned machine = header[18] | (header[19] << 8);
    if (machine != 62 /* EM_X86_64 */) return false;
    return relocatableObject ? type == 1 /* ET_REL */
                             : (type == 2 /* ET_EXEC */ || type == 3 /* ET_DYN */);
}

struct ProtectedPath {
    std::filesystem::path path;
    std::string label;
};

[[maybe_unused]] void guardArtifactDestination(const std::filesystem::path& destination,
                              const std::string& role,
                              bool implicit, bool relocatableObject,
                              const std::vector<ProtectedPath>& protectedPaths) {
    for (const auto& entry : protectedPaths) {
        if (!entry.path.empty() && sameFilePath(destination, entry.path)) {
            throw std::runtime_error(
                role + " path '" + destination.string() +
                "' is the same file as " + entry.label + " '" +
                entry.path.string() +
                "'; refusing to overwrite it with a build artifact. "
                "Choose a different output path.");
        }
    }
    std::error_code error;
    const auto status = std::filesystem::symlink_status(destination, error);
    if (error || status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    if (status.type() == std::filesystem::file_type::symlink) {
        throw std::runtime_error(
            role + " path '" + destination.string() +
            "' is a symlink; refusing to replace it with a build "
            "artifact. Remove the symlink or choose a different "
            "output path.");
    }
    if (status.type() != std::filesystem::file_type::regular) {
        throw std::runtime_error(
            role + " path '" + destination.string() +
            "' exists and is not a regular file; refusing to "
            "overwrite it. Choose a different output path.");
    }
    if (implicit && !looksLikePriorArtifact(destination, relocatableObject)) {
        throw std::runtime_error(
            "refusing to overwrite '" + destination.string() +
            "': the " + role +
            " path is implicit (you did not name it) and the existing "
            "file is not a prior Claw build artifact. Move or remove "
            "that file, or choose a different output path.");
    }
}

} // namespace

namespace claw::driver {

std::map<std::string, std::string> moduleSourcePaths(
    const claw::workspace::LoadedProject& project) {
    std::map<std::string, size_t> moduleNameCounts;
    for (const auto& unit : project.units) {
        ++moduleNameCounts[unit.ast->name];
    }
    std::map<std::string, std::string> modulePaths;
    for (const auto& unit : project.units) {
        // Only unambiguous names map to a file; a duplicate
        // module name keeps the entry-file fallback rather than
        // pointing at a wrong file.
        if (moduleNameCounts[unit.ast->name] == 1) {
            modulePaths[unit.ast->name] = unit.path.string();
        }
    }
    return modulePaths;
}

std::filesystem::path defaultNativeOutputPath(const claw::workspace::LoadedProject& project, NativeBuildProfile profile) {
    const std::string preferredName =
        project.config.has_value() && !project.config->name.empty()
            ? project.config->name
            : project.units[project.entryIndex].path.stem().string();
    const std::string fileName =
        sanitizeStem(preferredName) + std::string(nativeExecutableSuffix());
    if (project.structuredPackage) {
        return project.packageRoot / "target" /
            (profile == NativeBuildProfile::Release ? "release" : "debug") / fileName;
    }
    return project.packageRoot / "build" / fileName;
}

std::filesystem::path buildNativeExecutable(
    const claw::workspace::LoadedProject& project,
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units,
    const std::filesystem::path& outputPath,
    bool explicitOutput,
    claw::driver::NativeBuildProfile profile,
    const std::function<void(claw::driver::NativeBuildStage)>& onStage,
    const std::function<void()>& beforeLinkOutput) {
#if !defined(CLAW_ENABLE_LLVM_OBJECT)
    // Frontend-only variant (CLAW_WITHOUT_LLVM=ON): no native backend
    // is included. The driver rejects build/run early after parsing,
    // so this is a defensive boundary for direct callers; never fall
    // back silently to an external tool.
    throw std::runtime_error(
        "native backend 'llvm-direct-lld' is unavailable: this claw "
        "binary is a frontend-only build "
        "without LLVM (explicit CLAW_WITHOUT_LLVM=ON) and cannot build "
        "or run native executables. Rebuild Claw with LLVM SDK 23.1.3 "
        "(the CMake default, via CLAW_LLVM_CONFIG) to use the only "
        "backend, 'llvm-direct-lld'. No fallback was attempted.");
#endif
    // The one backend uses the runtime object Claw emits from IR;
    // no runtime C source is located or compiled at user build time.
    // A build writes the executable and its implicit <output>.cat.o
    // object only -- no .ll file, and no verified-IR string is
    // materialized. IR is on demand: `claw llvm [--release] <input>`.
    const auto absoluteOutput = std::filesystem::absolute(outputPath);
    auto nativeInputPath = absoluteOutput;
    nativeInputPath += ".cat.o";
    const auto outputDir = absoluteOutput.parent_path();
    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Lowering);
    }
    const auto lir = claw::frontend::buildLirProgram(entryModule, units);
    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Emitting);
    }
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    {
        // Admission runs before the output directory or any artifact
        // is touched, so a rejection leaves no trace (and keeps its
        // own diagnostic even when a stale artifact also sits in the
        // way). Only a backend-subset admission rejection gets the
        // boundary wording; a coded user diagnostic from admission
        // (the CAT0202 borrow-closure escape), builder, verifier and
        // I/O failures are reported as themselves.
        const auto rethrowWithBoundary = [&](const std::exception& error) -> void {
            const std::string message = error.what();
            if (message.rfind("unsupported for native compilation:", 0) != 0) {
                throw;
            }
            throw std::runtime_error(
                message + " The native backend (the only backend; no "
                "external clang) supports a defined subset of the "
                "language today; this program uses something outside "
                "that subset. No fallback was attempted.");
        };
        try {
            claw::codegen::admitDirectNativeProgram(
                lir, moduleSourcePaths(project));
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
        // Artifact guard, after admission and before the output
        // directory or any artifact is created: neither destination
        // may be a loaded source module, the input, or the project
        // manifest, and an implicit destination may not silently
        // clobber a file that is not a prior build artifact (see
        // guardArtifactDestination). `claw build collide/foo.ll
        // collide/foo` once replaced the source with generated IR
        // through the sibling .ll; that sibling no longer exists,
        // and the .cat.o sibling is guarded the same way.
        std::vector<ProtectedPath> protectedPaths;
        for (const auto& unit : project.units) {
            protectedPaths.push_back({unit.path, "the input source"});
        }
        if (!project.inputPath.empty()) {
            protectedPaths.push_back({project.inputPath, "the build input"});
        }
        if (project.configPath.has_value()) {
            protectedPaths.push_back(
                {*project.configPath, "the project manifest"});
        }
        guardArtifactDestination(absoluteOutput, "output",
                                 !explicitOutput, false, protectedPaths);
        guardArtifactDestination(nativeInputPath, "object artifact",
                                 true, true, protectedPaths);
        std::error_code dirError;
        if (!outputDir.empty() &&
            std::filesystem::exists(outputDir, dirError) &&
            !std::filesystem::is_directory(outputDir, dirError)) {
            throw std::runtime_error(
                "output directory '" + outputDir.string() +
                "' exists and is not a directory; choose a different "
                "output path.");
        }
        if (!outputDir.empty()) {
            std::filesystem::create_directories(outputDir);
        }
        try {
            claw::codegen::emitDirectNativeObject(
                lir, nativeInputPath,
                profile == NativeBuildProfile::Release,
                moduleSourcePaths(project));
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
    }
#endif

    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Linking);
    }
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    {
        // LLD in-process. Release links the single whole-program
        // .cat.o (program+runtime already merged, internalized and
        // globaldce'd in codegen); debug links the program object
        // plus a separate runtime IR object, keeping the faithful
        // layout. Link to a unique staging file in the output
        // directory and publish by rename only on success, so a
        // failed link leaves a prior executable byte-identical and
        // concurrent builds cannot clobber each other. No external
        // tool is spawned.
        const bool release = profile == NativeBuildProfile::Release;
        UniqueStagingFile stagingOutput = UniqueStagingFile::create(
            outputDir, absoluteOutput.filename().string() + ".claw-link-staging", "");
        std::optional<UniqueStagingFile> runtimeStaging;
        if (!release) {
            runtimeStaging.emplace(UniqueStagingFile::create(
                outputDir, absoluteOutput.filename().string() + ".claw-runtime-staging", ".o"));
        }
        try {
            if (runtimeStaging.has_value()) {
                claw::native::runtime::emitRuntimeObject(
                    runtimeStaging->path(), claw::codegen::nativeTargetTriple(),
                    false);
            }
            beforeLinkOutput();
            claw::native::link::linkElfExecutable(
                nativeInputPath,
                runtimeStaging.has_value()
                    ? std::optional<std::filesystem::path>(runtimeStaging->path())
                    : std::nullopt,
                stagingOutput.path(), release);
            publishStagingFile(stagingOutput.path(), absoluteOutput, true);
            stagingOutput.release();
        } catch (const std::exception& error) {
            // A failed link leaves the prior executable
            // byte-identical and leaves no .ll behind (builds write
            // none); point at the on-demand IR command instead.
            const std::string input =
                project.inputPath.empty()
                    ? std::string("<input>")
                    : project.inputPath.string();
            throw std::runtime_error(
                std::string(error.what()) +
                " No .ll file was written; inspect the IR with `claw llvm" +
                (release ? " --release " : " ") + input +
                " > output.ll`.");
        }
        return absoluteOutput;
    }
#endif
    (void)absoluteOutput;
    (void)nativeInputPath;
    throw std::runtime_error(
        "native backend 'llvm-direct-lld' is unavailable in this "
        "frontend-only build; no fallback was attempted.");
}

} // namespace claw::driver
