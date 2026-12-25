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

// Write text through a unique staging file + rename, so a pre-planted
// symlink at the destination is replaced, never followed.
void writeTextFileAtomic(const std::filesystem::path& path, const std::string& content) {
    UniqueStagingFile staging = UniqueStagingFile::create(
        path.parent_path(), path.filename().string() + ".claw-staging", "");
    {
        std::ofstream out(staging.path(), std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            throw std::runtime_error("Failed to write staging file '" +
                                     staging.path().string() + "'.");
        }
        out << content;
        out.flush();
        if (!out.good()) {
            throw std::runtime_error("Failed to flush staging file '" +
                                     staging.path().string() + "'.");
        }
    }
    publishStagingFile(staging.path(), path, false);
    staging.release();
}

std::string llvmArtifactNote(const std::filesystem::path& llvmPath) {
    return " Generated LLVM IR was left at '" + llvmPath.string() + "'.";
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
        "(the CMake default, via CLAW_LLVM_CONFIG) to use the product "
        "default 'llvm-direct-lld' backend. No fallback was attempted.");
#endif
    // Every remaining backend uses the runtime object Claw emits from
    // IR; no runtime C source is located or compiled at user build
    // time.
    const auto absoluteOutput = std::filesystem::absolute(outputPath);
    // Never publish the executable over one of the program's own
    // source files: `claw build main.cat main.cat` used to succeed
    // and replace the source with the ELF. Compare canonical forms
    // so `./main.cat`, symlinked directories, and hard links to a
    // unit are refused too, before any artifact is written.
    for (const auto& unit : project.units) {
        std::error_code ec;
        const bool sameFile = std::filesystem::equivalent(absoluteOutput, unit.path, ec);
        const bool samePath = !ec && sameFile;
        const bool sameCanonical =
            std::filesystem::weakly_canonical(absoluteOutput) ==
            std::filesystem::weakly_canonical(std::filesystem::absolute(unit.path));
        if (samePath || sameCanonical) {
            throw std::runtime_error(
                "output path '" + outputPath.string() +
                "' is the same file as the input source '" + unit.path.string() +
                "'; refusing to overwrite the source with the executable. "
                "Choose a different output path.");
        }
    }
    const auto outputDir = absoluteOutput.parent_path();
    const auto ensureOutputDir = [&]() {
        if (!outputDir.empty()) {
            std::filesystem::create_directories(outputDir);
        }
    };

    auto llvmOutputPath = absoluteOutput;
    llvmOutputPath.replace_extension(".ll");
    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Lowering);
    }
    const auto lir = claw::frontend::buildLirProgram(entryModule, units);
    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Emitting);
    }
    auto nativeInputPath = llvmOutputPath;
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    {
        // Admission runs before the output directory or any artifact is
        // touched, so a rejection leaves no trace. Only a
        // backend-subset admission rejection gets the boundary
        // wording; a coded user diagnostic from admission (the
        // CAT0202 borrow-closure escape), builder, verifier and
        // I/O failures are reported as themselves.
        const auto rethrowWithBoundary = [&](const std::exception& error) -> void {
            const std::string message = error.what();
            if (message.rfind("unsupported for native compilation:", 0) != 0) {
                throw;
            }
            throw std::runtime_error(
                message + " The 'llvm-direct-lld' backend (the default) "
                "supports a defined subset of the language today; this program "
                "uses something outside that subset. No fallback was attempted.");
        };
        try {
            claw::codegen::admitDirectNativeProgram(
                lir, moduleSourcePaths(project));
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
        ensureOutputDir();
        nativeInputPath = absoluteOutput;
        nativeInputPath += ".cat.o";
        std::string verifiedIr;
        try {
            verifiedIr = claw::codegen::emitDirectNativeObject(
                lir, nativeInputPath,
                profile == NativeBuildProfile::Release,
                moduleSourcePaths(project));
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
        writeTextFileAtomic(llvmOutputPath, verifiedIr);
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
            throw std::runtime_error(std::string(error.what()) + llvmArtifactNote(llvmOutputPath));
        }
        return absoluteOutput;
    }
#endif
    throw std::runtime_error(
        "native backend 'llvm-direct-lld' is unavailable in this "
        "frontend-only build; no fallback was attempted.");
}

} // namespace claw::driver
