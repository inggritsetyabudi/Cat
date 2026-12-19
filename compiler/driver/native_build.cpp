#include "driver/native_build.h"

#include "backend/codegen/llvm.h"
#if defined(CLAW_ENABLE_LLVM_OBJECT)
#include "backend/codegen/llvm_direct.h"
#include "backend/codegen/native_object.h"
#include "backend/linker/elf_linker.h"
#include "native/src/runtime_object.h"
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
#include "driver/windows_argv.h"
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

#if defined(_WIN32)
std::wstring widen(const std::filesystem::path& path) {
    return path.wstring();
}
#endif

#if !defined(_WIN32)
class TemporaryClangStderrFile {
public:
    static TemporaryClangStderrFile create() {
        const std::filesystem::path dir = std::filesystem::temp_directory_path();
        const std::string nameTemplate = (dir / "claw-clang-XXXXXX").string();
        std::vector<char> pathTemplate(nameTemplate.begin(), nameTemplate.end());
        pathTemplate.push_back('\0');
        const int fd = mkstemp(pathTemplate.data());
        if (fd == -1) {
            throw std::runtime_error("Unable to create a temporary clang diagnostics file for native build.");
        }

        int diagnosticsFd = fd;
        if (diagnosticsFd == STDERR_FILENO) {
            diagnosticsFd = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
            if (diagnosticsFd == -1) {
                const int duplicateError = errno;
                close(fd);
                unlink(pathTemplate.data());
                throw std::runtime_error(
                    "Unable to reserve a descriptor for temporary clang diagnostics (" +
                    std::string(std::strerror(duplicateError)) + ").");
            }
            if (close(fd) != 0) {
                const int closeError = errno;
                close(diagnosticsFd);
                unlink(pathTemplate.data());
                throw std::runtime_error(
                    "Unable to release the temporary clang diagnostics descriptor (" +
                    std::string(std::strerror(closeError)) + ").");
            }
        }

        try {
            return TemporaryClangStderrFile(std::filesystem::path(pathTemplate.data()), diagnosticsFd);
        } catch (...) {
            const int savedErrno = errno;
            close(diagnosticsFd);
            unlink(pathTemplate.data());
            errno = savedErrno;
            throw;
        }
    }

    TemporaryClangStderrFile(const TemporaryClangStderrFile&) = delete;
    TemporaryClangStderrFile& operator=(const TemporaryClangStderrFile&) = delete;

    ~TemporaryClangStderrFile() {
        if (fd_ >= 0) {
            close(fd_);
        }
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    int getDescriptor() const noexcept {
        return fd_;
    }

private:
    TemporaryClangStderrFile(std::filesystem::path path, int fd) noexcept
        : path_(std::move(path)), fd_(fd) {}

    std::filesystem::path path_;
    int fd_;
};

void reportSpawnFileActionsDestroyFailure(int error) noexcept {
    char message[256]{};
    const int count = std::snprintf(
        message,
        sizeof(message),
        "Warning: unable to release clang spawn file actions (%s).\n",
        std::strerror(error));
    if (count <= 0) {
        return;
    }

    const std::size_t length =
        count >= static_cast<int>(sizeof(message)) ? sizeof(message) - 1 : static_cast<std::size_t>(count);
    std::size_t written = 0;
    while (written < length) {
        const ssize_t result = write(STDERR_FILENO, message + written, length - written);
        if (result > 0) {
            written += static_cast<std::size_t>(result);
        } else if (result == -1 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

class ScopedSpawnFileActions {
public:
    explicit ScopedSpawnFileActions(posix_spawn_file_actions_t& actions) noexcept : actions_(&actions) {}
    ScopedSpawnFileActions(const ScopedSpawnFileActions&) = delete;
    ScopedSpawnFileActions& operator=(const ScopedSpawnFileActions&) = delete;

    ~ScopedSpawnFileActions() {
        if (initialized_) {
            const int error = destroy();
            if (error != 0) {
                reportSpawnFileActionsDestroyFailure(error);
            }
        }
    }

    int destroy() noexcept {
        if (!initialized_) {
            return 0;
        }
        initialized_ = false;
        return posix_spawn_file_actions_destroy(actions_);
    }

private:
    posix_spawn_file_actions_t* actions_;
    bool initialized_ = true;
};

std::string spawnFileActionsDestroyNote(int error) {
    if (error == 0) {
        return {};
    }
    return " Additionally, releasing clang spawn file actions failed (" + std::string(std::strerror(error)) + ").";
}

void forwardClangDiagnostics(int diagnosticsFd) {
    std::array<char, 8192> chunk{};
    off_t offset = 0;
    for (;;) {
        const ssize_t count = pread(diagnosticsFd, chunk.data(), chunk.size(), offset);
        if (count > 0) {
            std::cerr.write(chunk.data(), static_cast<std::streamsize>(count));
            offset += count;
            continue;
        }
        if (count == 0) {
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        throw std::runtime_error(
            "Unable to read the temporary clang diagnostics descriptor (" +
            std::string(std::strerror(errno)) + ").");
    }
}
#endif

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

std::filesystem::path locateRuntimeSource(const std::filesystem::path& compilerBinaryPath) {
    const auto normalizedCompiler = std::filesystem::absolute(compilerBinaryPath);
    const auto exeDir = normalizedCompiler.parent_path();
    const std::vector<std::filesystem::path> candidates = {
        exeDir / "runtime" / "native_runtime.c",
        exeDir.parent_path() / "runtime" / "native_runtime.c",
        exeDir.parent_path().parent_path() / "runtime" / "native_runtime.c",
        std::filesystem::current_path() / "runtime" / "native_runtime.c",
    };

    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate)) {
            return std::filesystem::absolute(candidate);
        }
    }

    throw std::runtime_error(
        "Unable to locate bundled native runtime source 'runtime/legacy/native_runtime.c' relative to compiler executable.");
}

std::string llvmArtifactNote(const std::filesystem::path& llvmPath) {
    return " Generated LLVM IR was left at '" + llvmPath.string() + "'.";
}

int runClangLink(
    const std::filesystem::path& llvmPath,
    const std::filesystem::path& runtimePath,
    const std::filesystem::path& outputPath,
    claw::driver::NativeBuildProfile profile,
    const std::function<void()>& beforeLinkOutput,
    const std::filesystem::path& nativeInputPath) {
#if defined(_WIN32)
#if defined(__x86_64__) || defined(_M_X64)
    const auto target = claw::codegen::nativeTargetTriple();
#endif
    const std::vector<std::wstring> argsStorage = {
        L"clang",
        profile == claw::driver::NativeBuildProfile::Release ? L"-O2" : L"-O0",
        L"-std=c11",
#if defined(__x86_64__) || defined(_M_X64)
        L"--target=" + std::wstring(target.begin(), target.end()),
#endif
        claw::driver::quoteWindowsCommandLineArgument(widen(nativeInputPath)),
        claw::driver::quoteWindowsCommandLineArgument(widen(runtimePath)),
        L"-o",
        claw::driver::quoteWindowsCommandLineArgument(widen(outputPath)),
    };

    std::vector<const wchar_t*> argv;
    argv.reserve(argsStorage.size() + 1);
    for (const auto& arg : argsStorage) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);

    beforeLinkOutput();
    const int result = _wspawnvp(_P_WAIT, L"clang", argv.data());
    if (result == -1) {
        throw std::runtime_error("Failed to launch `clang` from PATH while building native executable.");
    }
    return result;
#else
    TemporaryClangStderrFile diagnosticsFile = TemporaryClangStderrFile::create();
    const int diagnosticsFd = diagnosticsFile.getDescriptor();

    const std::vector<std::string> argsStorage = {
        "clang",
        profile == claw::driver::NativeBuildProfile::Release ? "-O2" : "-O0",
        "-std=c11",
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
        // Bind the existing GNU/Linux host contract, not an inferred vendor alias.
        // Other POSIX hosts retain their existing driver/deployment policy.
        "--target=" + std::string(claw::codegen::nativeTargetTriple()),
#endif
        nativeInputPath.string(),
        runtimePath.string(),
        "-o",
        outputPath.string(),
    };
    std::vector<char*> argv;
    argv.reserve(argsStorage.size() + 1);
    for (const auto& arg : argsStorage) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t fileActions;
    int setupError = posix_spawn_file_actions_init(&fileActions);
    if (setupError != 0) {
        throw std::runtime_error(
            "Unable to prepare stderr capture for `clang` (" + std::string(std::strerror(setupError)) + ")." +
            llvmArtifactNote(llvmPath));
    }
    ScopedSpawnFileActions scopedFileActions(fileActions);
    setupError = posix_spawn_file_actions_adddup2(&fileActions, diagnosticsFd, STDERR_FILENO);
    if (setupError == 0 && diagnosticsFd != STDERR_FILENO) {
        setupError = posix_spawn_file_actions_addclose(&fileActions, diagnosticsFd);
    }
    if (setupError != 0) {
        const int destroyError = scopedFileActions.destroy();
        throw std::runtime_error(
            "Unable to prepare stderr capture for `clang` (" + std::string(std::strerror(setupError)) + ")." +
            spawnFileActionsDestroyNote(destroyError) + llvmArtifactNote(llvmPath));
    }

    pid_t child = -1;
    const int spawnError = posix_spawnp(&child, "clang", &fileActions, nullptr, argv.data(), environ);
    const int destroyError = scopedFileActions.destroy();

    const auto stopAndForwardDiagnostics = [&]() {
        beforeLinkOutput();
        forwardClangDiagnostics(diagnosticsFd);
    };

    if (spawnError != 0) {
        stopAndForwardDiagnostics();
        const std::string destroyNote = spawnFileActionsDestroyNote(destroyError);
        if (spawnError == ENOENT || spawnError == EACCES || spawnError == ENOEXEC) {
            throw std::runtime_error(
                "`clang` could not be found or executed from PATH (posix_spawnp: " +
                std::string(std::strerror(spawnError)) + ")." + destroyNote + llvmArtifactNote(llvmPath));
        }
        throw std::runtime_error(
            "Unable to spawn the `clang` process (posix_spawnp failed: " +
            std::string(std::strerror(spawnError)) + ")." + destroyNote + llvmArtifactNote(llvmPath));
    }

    int status = 0;
    pid_t waited = -1;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited == -1 && errno == EINTR);
    if (waited == -1) {
        const int waitError = errno;
        stopAndForwardDiagnostics();
        throw std::runtime_error(
            "Unable to wait for the `clang` process (waitpid failed: " +
            std::string(std::strerror(waitError)) + ")." + spawnFileActionsDestroyNote(destroyError) +
            llvmArtifactNote(llvmPath));
    }

    stopAndForwardDiagnostics();
    if (destroyError != 0) {
        reportSpawnFileActionsDestroyFailure(destroyError);
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        throw std::runtime_error(
            "`clang` terminated by signal " + std::to_string(WTERMSIG(status)) + "." + llvmArtifactNote(llvmPath));
    }
    throw std::runtime_error("Unable to decode the `clang` process wait status." + llvmArtifactNote(llvmPath));
#endif
}

} // namespace

namespace claw::driver {

std::filesystem::path defaultNativeOutputPath(const claw::workspace::LoadedProject& project, NativeBuildProfile profile) {
    const std::string preferredName =
        project.config.has_value() && !project.config->name.empty()
            ? project.config->name
            : project.units[project.entryIndex].path.stem().string();
    if (project.structuredPackage) {
        return project.packageRoot / "target" /
            (profile == NativeBuildProfile::Release ? "release" : "debug") / sanitizeStem(preferredName);
    }
    return project.packageRoot / "build" / (sanitizeStem(preferredName) + ".exe");
}

std::filesystem::path buildNativeExecutable(
    const claw::workspace::LoadedProject& project,
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units,
    const std::filesystem::path& compilerBinaryPath,
    const std::filesystem::path& outputPath,
    claw::driver::NativeBuildProfile profile,
    const std::function<void(claw::driver::NativeBuildStage)>& onStage,
    const std::function<void()>& beforeLinkOutput,
    NativeBuildBackend backend) {
#if !defined(CLAW_ENABLE_LLVM_OBJECT)
    // Explicit no-LLVM variant (CLAW_WITHOUT_LLVM=ON): the product
    // default and every llvm-* backend are unavailable here. Reject
    // with the boundary named; never fall back silently to clang.
    const char* unavailableBackend =
        backend == NativeBuildBackend::LlvmObject ? "llvm-object" :
        backend == NativeBuildBackend::LlvmDirect ? "llvm-direct" :
        backend == NativeBuildBackend::LlvmDirectLld ? "llvm-direct-lld" : nullptr;
    if (unavailableBackend != nullptr) {
        throw std::runtime_error(
            std::string("native backend '") + unavailableBackend +
            "' is unavailable: this claw binary was built without LLVM "
            "(explicit CLAW_WITHOUT_LLVM=ON legacy-only variant). "
            "Rebuild Claw with LLVM (the CMake default, "
            "exact SDK 23.1.3 via CLAW_LLVM_CONFIG), or rerun explicitly "
            "with the deprecated --native-backend=clang. "
            "No fallback was attempted.");
    }
#endif
    // LLVM backends use the runtime object Claw emits from IR; they must
    // not locate or compile the runtime C source at user build time. Only
    // the explicit legacy clang backend still compiles native_runtime.c.
    const bool usesRuntimeIr = backend == NativeBuildBackend::LlvmObject ||
                               backend == NativeBuildBackend::LlvmDirect ||
                               backend == NativeBuildBackend::LlvmDirectLld;
    const auto runtimePath = usesRuntimeIr
                                 ? std::filesystem::path{}
                                 : locateRuntimeSource(compilerBinaryPath);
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
    if (backend == NativeBuildBackend::LlvmDirect ||
        backend == NativeBuildBackend::LlvmDirectLld) {
        // Admission runs before the output directory or any artifact is
        // touched, so a rejection leaves no trace. Only an admission
        // rejection gets the boundary/rerun wording; builder, verifier
        // and I/O failures are reported as themselves.
        const auto rethrowWithBoundary = [&](const std::exception& error) -> void {
            const std::string message = error.what();
            if (message.rfind("unsupported for native compilation:", 0) != 0) {
                throw;
            }
            const char* backendName =
                backend == NativeBuildBackend::LlvmDirectLld ? "llvm-direct-lld" : "llvm-direct";
            throw std::runtime_error(
                message + " The '" + backendName + "' backend" +
                (backend == NativeBuildBackend::LlvmDirectLld
                     ? " (the default)"
                     : "") +
                " supports a defined subset of the language today; this program "
                "uses something outside that subset. No fallback was attempted. The deprecated legacy "
                "external-clang path (--native-backend=clang) is not a "
                "fallback for this and may reject the same "
                "program; it is only for programs already known to work on "
                "that path.");
        };
        try {
            claw::codegen::admitDirectNativeProgram(lir);
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
        ensureOutputDir();
        nativeInputPath = absoluteOutput;
        nativeInputPath += ".cat.o";
        std::string verifiedIr;
        try {
            verifiedIr = claw::codegen::emitDirectNativeObject(
                lir, nativeInputPath, profile == NativeBuildProfile::Release);
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
        writeTextFileAtomic(llvmOutputPath, verifiedIr);
    } else
#endif
    {
        const std::string llvmIr = claw::codegen::emitNativeLlvmIr(lir, profile == NativeBuildProfile::Release);
        ensureOutputDir();
#if defined(CLAW_ENABLE_LLVM_OBJECT)
        if (backend == NativeBuildBackend::LlvmObject) {
            // Emit the object before publishing the .ll, so an emission
            // failure leaves the prior .ll byte-identical too.
            nativeInputPath = absoluteOutput;
            nativeInputPath += ".cat.o";
            try {
                const auto verifiedIr = claw::codegen::emitNativeObject(
                    llvmIr, nativeInputPath, profile == NativeBuildProfile::Release);
                writeTextFileAtomic(llvmOutputPath, verifiedIr);
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string(error.what()) + llvmArtifactNote(llvmOutputPath));
            }
        } else {
            writeTextFileAtomic(llvmOutputPath, llvmIr);
        }
#else
        writeTextFileAtomic(llvmOutputPath, llvmIr);
#endif
    }

    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Linking);
    }
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    if (backend == NativeBuildBackend::LlvmDirectLld) {
        // Runtime IR object + LLD in-process. Link to a unique staging
        // file in the output directory and publish by rename only on
        // success, so a failed link leaves a prior executable
        // byte-identical and concurrent builds cannot clobber each
        // other. No external tool is spawned.
        UniqueStagingFile stagingOutput = UniqueStagingFile::create(
            outputDir, absoluteOutput.filename().string() + ".claw-link-staging", "");
        UniqueStagingFile runtimeStaging = UniqueStagingFile::create(
            outputDir, absoluteOutput.filename().string() + ".claw-runtime-staging", ".o");
        try {
            claw::native::runtime::emitRuntimeObject(
                runtimeStaging.path(), claw::codegen::nativeTargetTriple(),
                profile == NativeBuildProfile::Release);
            beforeLinkOutput();
            claw::native::link::linkElfExecutable(
                nativeInputPath, runtimeStaging.path(), stagingOutput.path());
            publishStagingFile(stagingOutput.path(), absoluteOutput, true);
            stagingOutput.release();
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string(error.what()) + llvmArtifactNote(llvmOutputPath));
        }
        return absoluteOutput;
    }
#endif
    // Every clang-linked backend links to a unique staging file and
    // publishes by rename only on success, so a link failure cannot
    // truncate a prior executable.
    UniqueStagingFile stagingOutput = UniqueStagingFile::create(
        outputDir, absoluteOutput.filename().string() + ".claw-link-staging", "");
    auto linkRuntimePath = runtimePath;
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    std::optional<UniqueStagingFile> runtimeStaging;
    if (usesRuntimeIr) {
        runtimeStaging.emplace(UniqueStagingFile::create(
            outputDir, absoluteOutput.filename().string() + ".claw-runtime-staging", ".o"));
        claw::native::runtime::emitRuntimeObject(
            runtimeStaging->path(), claw::codegen::nativeTargetTriple(),
            profile == NativeBuildProfile::Release);
        linkRuntimePath = runtimeStaging->path();
    }
#endif
    const int result = runClangLink(llvmOutputPath, linkRuntimePath, stagingOutput.path(),
                                    profile, beforeLinkOutput, nativeInputPath);
    if (result != 0) {
        throw std::runtime_error(
            "`clang` exited with status " + std::to_string(result) +
            " while building the native executable. Generated LLVM IR was left at '" + llvmOutputPath.string() + "'.");
    }
    publishStagingFile(stagingOutput.path(), absoluteOutput, true);
    stagingOutput.release();

    return absoluteOutput;
}

} // namespace claw::driver
