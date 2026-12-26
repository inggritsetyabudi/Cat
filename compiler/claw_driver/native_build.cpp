#include "claw_driver/native_build.h"

#include "claw_driver/driver_artifact.h"
#include "claw_driver/driver_fs.h"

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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

using namespace claw::driver::artifact_detail;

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

#if defined(CLAW_DRIVER_FS_POSIX)
using claw::driver::fs_detail::Fd;

// Pin a directory by fd: canonicalize (resolving any symlink
// the user explicitly named in the path), then walk the
// canonical components O_NOFOLLOW so a component swapped
// afterwards cannot redirect the pin.
Fd pinDirectory(const std::filesystem::path& directory) {
    std::error_code error;
    const auto canonical = std::filesystem::canonical(directory, error);
    if (error) {
        throw std::runtime_error("Unable to open output directory '" +
                                 directory.string() + "' (" +
                                 error.message() + ").");
    }
    int err = 0;
    Fd fd = claw::driver::fs_detail::openDirPathComponents(canonical, err);
    if (!fd) {
        throw std::runtime_error("Unable to open output directory '" +
                                 directory.string() + "' (" +
                                 std::strerror(err) + ").");
    }
    return fd;
}

// A staging file created O_EXCL under a random name inside a
// pinned directory. Cleanup unlinks that entry inside the
// pinned directory (a swapped-in symlink loses only the
// link, never its target).
class UniqueStagingFile {
public:
    static UniqueStagingFile create(const Fd& directory,
                                    const std::filesystem::path& directoryPath,
                                    const std::string& stem) {
        int err = 0;
        Fd parentCopy = claw::driver::fs_detail::dupFd(directory.get(), err);
        if (!parentCopy) {
            throw std::runtime_error("Unable to stage a build artifact in '" +
                                     directoryPath.string() + "' (" +
                                     std::strerror(err) + ").");
        }
        std::string name;
        Fd file = claw::driver::fs_detail::createStagingAt(
            directory.get(), stem, name, err);
        if (!file) {
            throw std::runtime_error("Unable to create staging file in '" +
                                     directoryPath.string() + "' (" +
                                     std::strerror(err) + ").");
        }
        claw::driver::fs_detail::FileIdentity identity;
        if (!claw::driver::fs_detail::identityOfFd(file.get(), identity,
                                                   err)) {
            throw std::runtime_error("Unable to stage a build artifact in '" +
                                     directoryPath.string() + "' (" +
                                     std::strerror(err) + ").");
        }
        return UniqueStagingFile(std::move(parentCopy), name,
                                 directoryPath / name, std::move(file),
                                 identity);
    }

    UniqueStagingFile(const UniqueStagingFile&) = delete;
    UniqueStagingFile& operator=(const UniqueStagingFile&) = delete;
    UniqueStagingFile(UniqueStagingFile&& other) noexcept
        : parent_(std::move(other.parent_)), name_(std::move(other.name_)),
          path_(std::move(other.path_)), file_(std::move(other.file_)),
          identity_(other.identity_), owned_(other.owned_) {
        other.owned_ = false;
    }

    ~UniqueStagingFile() {
        if (owned_ && parent_ && file_) {
            // Unlink only our own staging inode inside the
            // pinned directory. Every writer now writes
            // through the held fd (object/runtime emission,
            // build-info) or copies into it (the LLD output),
            // so the staging identity never legitimately
            // changes; an entry swapped onto the staging name
            // -- symlink or regular sentinel -- is a different
            // inode and is left exactly where it is instead of
            // being deleted by cleanup (integration batch 32).
            int ignored = 0;
            claw::driver::fs_detail::unlinkIfSameInodeAt(
                parent_.get(), name_.c_str(), file_.get(), ignored);
        }
    }

    const std::filesystem::path& path() const noexcept { return path_; }
    const std::string& name() const noexcept { return name_; }
    int parentFd() const noexcept { return parent_.get(); }
    int fd() const noexcept { return file_.get(); }
    const claw::driver::fs_detail::FileIdentity& identity()
        const noexcept {
        return identity_;
    }
    void release() noexcept { owned_ = false; }

private:
    UniqueStagingFile(Fd parent, std::string name,
                      std::filesystem::path path, Fd file,
                      claw::driver::fs_detail::FileIdentity identity)
        : parent_(std::move(parent)), name_(std::move(name)),
          path_(std::move(path)), file_(std::move(file)),
          identity_(identity) {}
    Fd parent_;
    std::string name_;
    std::filesystem::path path_;
    Fd file_;
    claw::driver::fs_detail::FileIdentity identity_;
    bool owned_ = true;
};

// Publish-time re-validation of the old destination inside
// the pinned directory: regular file, not a protected
// source/input/manifest inode, and -- for implicit
// destinations -- still a proven prior Claw artifact. A
// symlink swapped in after preflight is refused as a symlink
// (O_NOFOLLOW), never written through; its target sentinel
// stays byte-identical.
struct PublishValidator {
    Destination destination;
    std::vector<std::pair<dev_t, ino_t>> protectedInodes;
    std::string refusal;

    int operator()(int parentFd, const char* name,
                   claw::driver::fs_detail::FileIdentity& validated,
                   int& err) {
        using namespace claw::driver::fs_detail;
        Fd file = openFileAtNoFollow(parentFd, name, err);
        if (!file) {
            if (err == ELOOP) {
                refusal = "is a symlink";
                err = 0;
                return 0;
            }
            if (err == ENOENT) {
                refusal = "vanished during the build";
                err = 0;
                return 0;
            }
            return -1;
        }
        struct stat st {};
        if (::fstat(file.get(), &st) != 0) {
            err = errno;
            return -1;
        }
        if (!S_ISREG(st.st_mode)) {
            refusal = "is not a regular file";
            err = 0;
            return 0;
        }
        // Exactly the file judged at preflight may be
        // replaced. An explicit output may replace the
        // regular file the user pointed at -- not a
        // different regular file swapped onto the path
        // during the build, and not a file planted where
        // the destination was absent; an implicit path may
        // replace its proven prior artifact -- not a marked
        // copy swapped in afterwards (integration batch 32).
        if (!destination.expectedPresent ||
            static_cast<unsigned long long>(st.st_dev) !=
                destination.expectedDevice ||
            static_cast<unsigned long long>(st.st_ino) !=
                destination.expectedInode) {
            refusal = destination.expectedPresent
                          ? "changed during the build (a different "
                            "file is there now)"
                          : "appeared during the build";
            err = 0;
            return 0;
        }
        validated =
            claw::driver::fs_detail::identityOfStat(st);
        for (const auto& [device, inode] : protectedInodes) {
            if (st.st_dev == device && st.st_ino == inode) {
                refusal = "is the same file as a source/input file";
                err = 0;
                return 0;
            }
        }
        if (destination.implicit &&
            !looksLikePriorArtifactFd(
                file.get(), static_cast<std::uint64_t>(st.st_size),
                destination.relocatableObject)) {
            refusal = "is not a prior Claw build artifact";
            err = 0;
            return 0;
        }
        err = 0;
        return 1;
    }
};

std::vector<std::pair<dev_t, ino_t>> protectedInodesOf(
    const std::vector<ProtectedPath>& protectedPaths) {
    std::vector<std::pair<dev_t, ino_t>> inodes;
    for (const auto& entry : protectedPaths) {
        struct stat st {};
        if (!entry.path.empty() &&
            ::stat(entry.path.c_str(), &st) == 0) {
            inodes.emplace_back(st.st_dev, st.st_ino);
        }
    }
    return inodes;
}

// Publish one staging file over its destination inside the
// pinned parent directory, preserving a prior regular file's
// permission bits (owner-execute added for executables, never
// widened). Refusal leaves the destination and any sentinel
// it points at byte-identical, with no half-written artifact.
void publishArtifact(
    UniqueStagingFile& staging, const Destination& destination,
    bool executable,
    const std::vector<std::pair<dev_t, ino_t>>& protectedInodes) {
    using namespace claw::driver::fs_detail;
    const std::string destName = destination.publish.filename().string();
    // Permission bits from the file being replaced, when it is
    // a regular file at preflight; defaults otherwise.
    mode_t mode = executable ? 0755 : 0644;
    {
        int err = 0;
        Fd prior = openFileAtNoFollow(staging.parentFd(),
                                      destName.c_str(), err);
        if (prior) {
            struct stat st {};
            if (::fstat(prior.get(), &st) == 0 && S_ISREG(st.st_mode) &&
                destination.expectedPresent &&
                static_cast<unsigned long long>(st.st_dev) ==
                    destination.expectedDevice &&
                static_cast<unsigned long long>(st.st_ino) ==
                    destination.expectedInode) {
                mode = st.st_mode & 0777;
                if (executable && (mode & 0100) == 0) {
                    mode |= 0100;
                }
            }
        }
    }
    // Permissions on our held staging fd, never by name: a
    // swapped staging entry must not be chmod'ed.
    if (::fchmod(staging.fd(), mode) != 0) {
        throw std::runtime_error(
            "Unable to set permissions on staging file '" +
            staging.path().string() + "'.");
    }
    PublishValidator validator{destination, protectedInodes, {}};
    int err = 0;
    bool refused = false;
    const auto validate = [&validator](
                              int parentFd, const char* name,
                              claw::driver::fs_detail::FileIdentity&
                                  validated,
                              int& validateErr) {
        return validator(parentFd, name, validated, validateErr);
    };
    if (!publishStagingAt(staging.parentFd(), staging.name().c_str(),
                          destName.c_str(), staging.identity(),
                          validate, err, refused)) {
        if (refused) {
            throw std::runtime_error(
                "refusing to overwrite '" + destination.display.string() +
                "': the " + destination.role + " path " +
                (validator.refusal.empty()
                     ? std::string("is not replaceable")
                     : validator.refusal) +
                ". Nothing was overwritten; move or remove that file, "
                "or choose a different output path.");
        }
        throw std::runtime_error("Unable to publish '" +
                                 destination.display.string() + "' (" +
                                 std::strerror(err) + ").");
    }
    staging.release();
}

// LLD is the one writer that cannot take an fd: it publishes
// its output by renaming a temporary over the -o path
// (measured integration batch 32: a staging name swapped for a
// symlink loses only the link and the sentinel target stays
// byte-identical, but a regular sentinel file swapped onto
// the staging name is replaced and lost, rc 0). So LLD
// never writes into the output directory at all: it links
// into a private 0700 directory created with mkdtemp under
// the system temp directory (sticky, so another user who
// can write the project folder cannot rename or enter it),
// and the linked bytes are then copied through held fds
// into the O_EXCL staging file inside the pinned output
// directory, whose identity the publish step verifies. A
// same-uid process can still enter the private directory;
// it can equally write the sentinel directly, so that is
// the documented boundary, not a claim. Inputs reach LLD as
// /proc/self/fd paths on Linux (in-process link, the fds
// stay open across it), so a swapped .cat.o/runtime name
// cannot substitute the object being linked either.
class PrivateLinkDirectory {
public:
    static PrivateLinkDirectory create() {
        std::error_code error;
        std::filesystem::path base =
            std::filesystem::temp_directory_path(error);
        if (error) {
            base = "/tmp";
        }
        std::string pattern =
            (base / "claw-link-XXXXXX").string();
        std::vector<char> buffer(pattern.begin(), pattern.end());
        buffer.push_back('\0');
        if (::mkdtemp(buffer.data()) == nullptr) {
            throw std::runtime_error(
                "Unable to create a private link directory in '" +
                base.string() + "' (" + std::strerror(errno) +
                ").");
        }
        PrivateLinkDirectory dir;
        dir.path_ = buffer.data();
        int err = 0;
        dir.fd_ = claw::driver::fs_detail::openDirPathComponents(
            std::filesystem::canonical(dir.path_), err);
        if (!dir.fd_ ||
            !claw::driver::fs_detail::identityOfFd(dir.fd_.get(),
                                                   dir.identity_,
                                                   err)) {
            throw std::runtime_error(
                "Unable to pin the private link directory '" +
                dir.path_.string() + "'.");
        }
        return dir;
    }

    PrivateLinkDirectory() = default;
    PrivateLinkDirectory(const PrivateLinkDirectory&) = delete;
    PrivateLinkDirectory& operator=(const PrivateLinkDirectory&) =
        delete;
    PrivateLinkDirectory(PrivateLinkDirectory&& other) noexcept
        : path_(std::move(other.path_)), fd_(std::move(other.fd_)),
          identity_(other.identity_) {
        other.path_.clear();
    }
    ~PrivateLinkDirectory() {
        if (path_.empty()) {
            return;
        }
        // Remove only our own output entry and folder,
        // identity-checked: anything swapped in is left.
        if (fd_) {
            int err = 0;
            claw::driver::fs_detail::FileIdentity current;
            if (claw::driver::fs_detail::identityAt(
                    fd_.get(), "out", current, err) &&
                current.present && outputIdentity_.present &&
                current == outputIdentity_) {
                int ignored = 0;
                claw::driver::fs_detail::unlinkAt(fd_.get(), "out",
                                                  false, ignored);
            }
        }
        struct stat st {};
        if (::lstat(path_.c_str(), &st) == 0 &&
            claw::driver::fs_detail::identityOfStat(st) ==
                identity_) {
            ::rmdir(path_.c_str());
        }
    }

    const std::filesystem::path& path() const noexcept { return path_; }
    std::filesystem::path outputPath() const { return path_ / "out"; }
    int fd() const noexcept { return fd_.get(); }
    void noteOutputIdentity(
        const claw::driver::fs_detail::FileIdentity& identity) {
        outputIdentity_ = identity;
    }

private:
    std::filesystem::path path_;
    Fd fd_;
    claw::driver::fs_detail::FileIdentity identity_;
    claw::driver::fs_detail::FileIdentity outputIdentity_;
};

// Copy the linked executable from the private link
// directory into the pinned staging file, fd to fd. The
// private output is opened O_NOFOLLOW inside the pinned
// private directory and must be a regular file; the staging
// inode is truncated and rewritten in place, so its
// identity is the one publish verifies.
void copyLinkedOutput(PrivateLinkDirectory& linkDir,
                      UniqueStagingFile& staging) {
    using namespace claw::driver::fs_detail;
    int err = 0;
    Fd linked = openFileAtNoFollow(linkDir.fd(), "out", err);
    struct stat st {};
    if (!linked || ::fstat(linked.get(), &st) != 0 ||
        !S_ISREG(st.st_mode)) {
        throw std::runtime_error(
            "Cat LLD link produced no regular output file in '" +
            linkDir.path().string() + "'.");
    }
    linkDir.noteOutputIdentity(identityOfStat(st));
    if (::lseek(staging.fd(), 0, SEEK_SET) < 0 ||
        ::ftruncate(staging.fd(), 0) != 0) {
        throw std::runtime_error(
            "Unable to stage the linked executable in '" +
            staging.path().string() + "'.");
    }
    std::vector<char> buffer(64 * 1024);
    for (;;) {
        const ssize_t got = ::read(linked.get(), buffer.data(),
                                   buffer.size());
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error(
                "Unable to read the linked executable (" +
                std::string(std::strerror(errno)) + ").");
        }
        if (got == 0) {
            break;
        }
        if (!writeAll(staging.fd(),
                      std::string_view(buffer.data(),
                                       static_cast<size_t>(got)),
                      err)) {
            throw std::runtime_error(
                "Unable to stage the linked executable in '" +
                staging.path().string() + "' (" +
                std::strerror(err) + ").");
        }
    }
}

#else
// Non-POSIX fallback (no native backend there today; Windows
// CLI filesystem behavior is not live-proven): path-based
// staging + rename, with the same prior-artifact proof and
// explicit-output contract judged at preflight. Explicit
// symlink following is a POSIX-proven behavior; here a
// symlinked destination is still refused.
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
#endif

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

NativeBuildResult buildNativeExecutable(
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
        // directory or any artifact is created. the ratified design rule
        // (26 Dec 2026): an explicitly named output may replace
        // the regular file the user pointed at (a symlink there
        // is followed to its target, link preserved), never a
        // source/input/manifest through any spelling; implicit
        // destinations (the .cat.o always, the default output,
        // build-info and auxiliary folders) may replace only a
        // proven prior Claw artifact -- a forged ELF header is
        // not proof. Publish re-validates inside the pinned
        // directory, so a swap after this preflight is judged
        // again at replacement time.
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
        const bool release = profile == NativeBuildProfile::Release;
        const Destination outputDestination = resolveOutputDestination(
            absoluteOutput, explicitOutput, protectedPaths);
        Destination objectDestination;
        objectDestination.display = nativeInputPath;
        objectDestination.publish = nativeInputPath;
        objectDestination.role = "object artifact";
        objectDestination.implicit = true;
        objectDestination.relocatableObject = true;
        guardDestination(objectDestination, protectedPaths);
        if (sameFilePath(outputDestination.publish,
                         objectDestination.publish)) {
            throw std::runtime_error(
                "output path '" + absoluteOutput.string() +
                "' resolves to the same file as its implicit object "
                "artifact '" +
                nativeInputPath.string() +
                "'; refusing to overwrite it. Choose a different "
                "output path.");
        }
        guardImplicitOutputParent(project, explicitOutput, release);
        const auto buildInfoIdentities =
            guardStructuredAuxiliary(project, outputDir, release);
#if defined(CLAW_DRIVER_FS_POSIX)
        // Protected source/input/manifest identities are
        // captured once, at preflight: re-stating their paths
        // at publish time would adopt whatever a swap put
        // there and stop protecting the original inode.
        const auto protectedInodes =
            protectedInodesOf(protectedPaths);
#endif
        const auto ensureDirectory = [](const std::filesystem::path& dir) {
            if (dir.empty()) {
                return;
            }
            std::error_code dirError;
            if (std::filesystem::exists(dir, dirError) &&
                !std::filesystem::is_directory(dir, dirError)) {
                throw std::runtime_error(
                    "output directory '" + dir.string() +
                    "' exists and is not a directory; choose a "
                    "different output path.");
            }
            std::filesystem::create_directories(dir, dirError);
            if (dirError) {
                throw std::runtime_error(
                    "Unable to create output directory '" + dir.string() +
                    "' (" + dirError.message() + ").");
            }
        };
#if defined(CLAW_DRIVER_FS_POSIX)
        Fd objectDirFd;
        Fd outputDirFd;
        if (!explicitOutput) {
            // Implicit output parent (build/ or
            // target/debug|release/ under the package root):
            // create/pin it component by component inside the
            // pinned package root with O_NOFOLLOW, so a
            // component swapped for a symlink after the
            // preflight guard refuses instead of redirecting
            // staging and publish outside the project
            // (integration batch 32: path-based create_directories +
            // canonical pin followed the swapped link).
            Fd parentFd = pinDirectory(project.packageRoot);
            const std::vector<std::string> components =
                project.structuredPackage
                    ? std::vector<std::string>{
                          "target", release ? "release" : "debug"}
                    : std::vector<std::string>{"build"};
            for (const std::string& component : components) {
                int err = 0;
                Fd next = claw::driver::fs_detail::ensureDirAt(
                    parentFd.get(), component.c_str(), err);
                if (!next) {
                    throw std::runtime_error(
                        "refusing to write build artifacts through '" +
                        outputDir.string() +
                        "': it is not a real folder inside the "
                        "project (" +
                        std::strerror(err) +
                        "). Move or remove the symlink or file "
                        "there, or choose a different output path.");
                }
                parentFd = std::move(next);
            }
            int err = 0;
            objectDirFd = claw::driver::fs_detail::dupFd(
                parentFd.get(), err);
            outputDirFd = std::move(parentFd);
            if (!objectDirFd) {
                throw std::runtime_error(
                    "Unable to pin output directory '" +
                    outputDir.string() + "'.");
            }
        } else {
            ensureDirectory(outputDir);
            ensureDirectory(outputDestination.publish.parent_path());
            // Pin both publish directories (the .cat.o beside
            // the named output; the executable at its
            // resolved target) and stage everything inside
            // them O_EXCL, so no swap after preflight can
            // redirect a write. Symlinks in the explicitly
            // named parent path are the user's own path and
            // resolve as the kernel would resolve them.
            objectDirFd = pinDirectory(outputDir);
            outputDirFd =
                pinDirectory(outputDestination.publish.parent_path());
        }
        UniqueStagingFile objectStaging = UniqueStagingFile::create(
            objectDirFd, outputDir,
            absoluteOutput.filename().string() + ".cat.o");
        try {
            // Emit into the held staging fd, never by path: a
            // staging name swapped during emission cannot
            // redirect the object write or be replaced by it.
            claw::codegen::emitDirectNativeObjectFd(
                lir, objectStaging.fd(), release,
                moduleSourcePaths(project));
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
        publishArtifact(objectStaging, objectDestination, false,
                        protectedInodes);
        // Hold the published .cat.o open by identity for the
        // link: LLD reads it through this fd, so swapping
        // the .cat.o name afterwards cannot substitute the
        // object being linked.
        Fd catObjectFd;
        {
            int err = 0;
            catObjectFd = claw::driver::fs_detail::openFileAtNoFollow(
                objectDirFd.get(),
                objectDestination.publish.filename().string().c_str(),
                err);
            claw::driver::fs_detail::FileIdentity published;
            if (!catObjectFd ||
                !claw::driver::fs_detail::identityOfFd(
                    catObjectFd.get(), published, err) ||
                published != objectStaging.identity()) {
                throw std::runtime_error(
                    "Unable to hold the object artifact '" +
                    nativeInputPath.string() +
                    "' for linking; it changed during the build.");
            }
        }
#else
        ensureDirectory(outputDir);
        ensureDirectory(outputDestination.publish.parent_path());
        try {
            claw::codegen::emitDirectNativeObject(
                lir, nativeInputPath, release,
                moduleSourcePaths(project));
        } catch (const std::exception& error) {
            rethrowWithBoundary(error);
        }
#endif
        if (onStage) {
            onStage(claw::driver::NativeBuildStage::Linking);
        }
        // LLD in-process. Release links the single whole-program
        // .cat.o (program+runtime already merged, internalized and
        // globaldce'd in codegen); debug links the program object
        // plus a separate runtime IR object, keeping the faithful
        // layout. LLD links into a private directory (it
        // publishes by rename over its -o path, so it must
        // never name a staging entry in the output folder);
        // the bytes are copied fd-to-fd into the unique
        // staging file in the pinned output directory and
        // published only on success, so a failed link leaves
        // a prior executable byte-identical and concurrent
        // builds cannot clobber each other. No external tool
        // is spawned.
#if defined(CLAW_DRIVER_FS_POSIX)
        UniqueStagingFile stagingOutput = UniqueStagingFile::create(
            outputDirFd, outputDestination.publish.parent_path(),
            absoluteOutput.filename().string() + ".claw-link-staging");
        std::optional<UniqueStagingFile> runtimeStaging;
        if (!release) {
            runtimeStaging.emplace(UniqueStagingFile::create(
                outputDirFd, outputDestination.publish.parent_path(),
                absoluteOutput.filename().string() +
                    ".claw-runtime-staging"));
        }
#else
        UniqueStagingFile stagingOutput = UniqueStagingFile::create(
            outputDir,
            absoluteOutput.filename().string() + ".claw-link-staging", "");
        std::optional<UniqueStagingFile> runtimeStaging;
        if (!release) {
            runtimeStaging.emplace(UniqueStagingFile::create(
                outputDir,
                absoluteOutput.filename().string() +
                    ".claw-runtime-staging",
                ".o"));
        }
#endif
        try {
#if defined(CLAW_DRIVER_FS_POSIX)
            if (runtimeStaging.has_value()) {
                claw::native::runtime::emitRuntimeObjectFd(
                    runtimeStaging->fd(),
                    claw::codegen::nativeTargetTriple(), false);
            }
            beforeLinkOutput();
            PrivateLinkDirectory linkDir =
                PrivateLinkDirectory::create();
#if defined(__linux__)
            const std::filesystem::path catObjectInput =
                "/proc/self/fd/" +
                std::to_string(catObjectFd.get());
            const std::optional<std::filesystem::path> runtimeInput =
                runtimeStaging.has_value()
                    ? std::optional<std::filesystem::path>(
                          "/proc/self/fd/" +
                          std::to_string(runtimeStaging->fd()))
                    : std::nullopt;
#else
            const std::filesystem::path catObjectInput =
                nativeInputPath;
            const std::optional<std::filesystem::path> runtimeInput =
                runtimeStaging.has_value()
                    ? std::optional<std::filesystem::path>(
                          runtimeStaging->path())
                    : std::nullopt;
#endif
            claw::native::link::linkElfExecutable(
                catObjectInput, runtimeInput, linkDir.outputPath(),
                release,
                project.config.has_value()
                    ? project.config->linkLibraries
                    : std::vector<std::string>{});
            copyLinkedOutput(linkDir, stagingOutput);
            publishArtifact(stagingOutput, outputDestination, true,
                            protectedInodes);
#else
            if (runtimeStaging.has_value()) {
                claw::native::runtime::emitRuntimeObject(
                    runtimeStaging->path(),
                    claw::codegen::nativeTargetTriple(), false);
            }
            beforeLinkOutput();
            claw::native::link::linkElfExecutable(
                nativeInputPath,
                runtimeStaging.has_value()
                    ? std::optional<std::filesystem::path>(
                          runtimeStaging->path())
                    : std::nullopt,
                stagingOutput.path(), release,
                project.config.has_value()
                    ? project.config->linkLibraries
                    : std::vector<std::string>{});
            publishStagingFile(stagingOutput.path(),
                               outputDestination.publish, true);
            stagingOutput.release();
#endif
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
        return NativeBuildResult{absoluteOutput,
                                 buildInfoIdentities};
    }
#endif
    (void)absoluteOutput;
    (void)nativeInputPath;
    throw std::runtime_error(
        "native backend 'llvm-direct-lld' is unavailable in this "
        "frontend-only build; no fallback was attempted.");
}

// Structured-build auxiliary output (deps/, examples/,
// build-info/, symbols/, target/build/...): implicit paths
// the user never named, guarded before the build in
// buildNativeExecutable and re-judged here at write time.
// Folders are created only when absent and never followed
// through a symlink; build-info files are published from
// O_EXCL staging inside the pinned build-info folder with
// the same validate-and-exchange publish as artifacts, so a
// user file or symlink swapped in after preflight is refused
// with its sentinel byte-identical instead of truncated.
void writeStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& builtPath, NativeBuildProfile profile,
    const std::string& projectName,
    const std::vector<BuildInfoIdentity>& buildInfoIdentities) {
    if (!project.structuredPackage) {
        return;
    }
    const bool release = profile == NativeBuildProfile::Release;
    const auto outputParent = builtPath.parent_path();
#if defined(CLAW_DRIVER_FS_POSIX)
    // Create/pin every auxiliary folder fd-relative with
    // O_NOFOLLOW: guardAuxiliaryDirectory gives the tutor
    // for a pre-existing symlink/file, and ensureDirAt is
    // the race backstop -- a folder swapped for a symlink
    // after the guard refuses here instead of redirecting
    // creation (or the build-info publish, whose pinned
    // folder is the ensureDirAt result, never a canonicalized
    // path that would follow the swapped link) outside the
    // project (integration batch 32).
    Fd infoDirFd;
    {
        const auto ensureUnder = [](const Fd& parent,
                                    const std::string& component,
                                    const std::filesystem::path& display) {
            int err = 0;
            Fd next = claw::driver::fs_detail::ensureDirAt(
                parent.get(), component.c_str(), err);
            if (!next) {
                throw std::runtime_error(
                    "refusing to write build artifacts through '" +
                    display.string() +
                    "': it exists and is not a real folder (a "
                    "symlink or regular file there is never "
                    "followed or replaced by an implicit build "
                    "path). Move or remove it, or choose a "
                    "different output path.");
            }
            return next;
        };
        for (const auto& dir :
             auxiliaryDirectories(project, outputParent, release)) {
            guardAuxiliaryDirectory(dir);
        }
        Fd outputParentFd = pinDirectory(outputParent);
        std::vector<std::string> beside = {"deps", "examples",
                                           "build-info"};
        if (!release) {
            beside.push_back("symbols");
        }
        for (const std::string& component : beside) {
            Fd next = ensureUnder(outputParentFd, component,
                                  outputParent / component);
            if (component == "build-info") {
                infoDirFd = std::move(next);
            }
        }
        Fd rootFd = pinDirectory(project.packageRoot);
        for (const char* sub :
             {"target", "target/build", "target/build/cache",
              "target/build/cache/source",
              "target/build/cache/dependency",
              "target/build/cache/metadata",
              "target/build/intermediate",
              "target/build/intermediate/ast",
              "target/build/intermediate/hir",
              "target/build/intermediate/mir",
              "target/build/intermediate/lir", "target/build/objects",
              "target/build/diagnostics",
              "target/build/fingerprints",
              "target/build/incremental"}) {
            Fd current;
            {
                int err = 0;
                current = claw::driver::fs_detail::dupFd(rootFd.get(),
                                                         err);
                if (!current) {
                    throw std::runtime_error(
                        "Unable to pin project folder '" +
                        project.packageRoot.string() + "'.");
                }
            }
            std::filesystem::path display = project.packageRoot;
            for (const auto& part : std::filesystem::path(sub)) {
                display /= part;
                current = ensureUnder(current, part.string(), display);
            }
        }
    }
#else
    (void)buildInfoIdentities;
    for (const auto& dir :
         auxiliaryDirectories(project, outputParent, release)) {
        guardAuxiliaryDirectory(dir);
        std::error_code error;
        std::filesystem::create_directories(dir, error);
        if (error) {
            throw std::runtime_error(
                "Unable to create build folder '" + dir.string() +
                "' (" + error.message() + ").");
        }
        guardAuxiliaryDirectory(dir);
    }
#endif
    const auto infoDir = outputParent / "build-info";
    const std::string entry =
        project.config.has_value() && !project.config->entry.empty()
            ? project.config->entry
            : "main.cat";
    std::string dependencyInfo;
    if (project.config.has_value()) {
        for (const auto& [name, version] : project.config->dependencies) {
            dependencyInfo += name + " " + version + "\n";
        }
    }
#ifndef CLAW_VERSION
#define CLAW_VERSION "unknown"
#endif
    const auto jsonEscape = [](const std::string& text) {
        std::string out;
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                out += ' ';
            } else {
                out += c;
            }
        }
        return out;
    };
    // Every build-info file carries the claw-artifact-v1
    // marker (integration batch 31): the exact marked format is the
    // prior-artifact proof guardAuxiliaryFile and the publish
    // validator judge, so a merely similar user file at these
    // implicit paths is refused instead of replaced. The
    // entry is always "main.cat" (config rejects any other);
    // it is written from the config value regardless, and the
    // proof accepts exactly that.
    const std::vector<std::pair<std::string, std::string>> files = {
        {"build.json",
         "{\"name\":\"" + jsonEscape(projectName) +
             "\",\"profile\":\"" + (release ? "release" : "debug") +
             "\",\"entry\":\"" + jsonEscape(entry) +
             "\",\"generator\":\"claw-artifact-v1\"}\n"},
        {"compiler-version",
         std::string(CLAW_VERSION) + "\nclaw-artifact-v1\n"},
        {"dependency-info", "# claw-artifact-v1\n" + dependencyInfo},
    };
#if defined(CLAW_DRIVER_FS_POSIX)
    for (const auto& [name, content] : files) {
        UniqueStagingFile staging =
            UniqueStagingFile::create(infoDirFd, infoDir, name);
        {
            int err = 0;
            // Write through the held staging fd, never by
            // name: a staging entry swapped for a regular
            // sentinel must not be overwritten in place.
            if (!claw::driver::fs_detail::writeAll(staging.fd(),
                                                   content, err)) {
                throw std::runtime_error(
                    "Unable to write build-info file '" +
                    (infoDir / name).string() + "'.");
            }
        }
        // Exactly the build-info file judged before the
        // build (or its judged absence) may be replaced; a
        // marked copy swapped in during the build is a
        // different file and is refused intact.
        BuildInfoIdentity expected;
        expected.name = name;
        bool expectedKnown = false;
        for (const auto& identity : buildInfoIdentities) {
            if (identity.name == name) {
                expected = identity;
                expectedKnown = true;
            }
        }
        if (!expectedKnown) {
            int err = 0;
            claw::driver::fs_detail::FileIdentity current;
            if (claw::driver::fs_detail::identityAt(
                    infoDirFd.get(), name.c_str(), current, err) &&
                current.present) {
                expected.present = true;
                expected.device =
                    static_cast<unsigned long long>(current.device);
                expected.inode =
                    static_cast<unsigned long long>(current.inode);
            }
        }
        const auto validate = [&name, &expected, &infoDir](
                                  int parentFd, const char* entryName,
                                  claw::driver::fs_detail::FileIdentity&
                                      validated,
                                  int& err) -> int {
            using namespace claw::driver::fs_detail;
            struct stat st {};
            if (!statAtNoFollow(parentFd, entryName, st, err)) {
                if (err == ENOENT) {
                    err = 0;
                    return 0;
                }
                return -1;
            }
            if (!S_ISREG(st.st_mode)) {
                err = 0;
                return 0;
            }
            if (!expected.present ||
                static_cast<unsigned long long>(st.st_dev) !=
                    expected.device ||
                static_cast<unsigned long long>(st.st_ino) !=
                    expected.inode) {
                err = 0;
                return 0;
            }
            validated =
                claw::driver::fs_detail::identityOfStat(st);
            // Judge the old file's exact shape from its fd.
            Fd file = openFileAtNoFollow(parentFd, entryName, err);
            if (!file) {
                return err == ELOOP ? 0 : -1;
            }
            std::string old;
            char buffer[4096];
            for (;;) {
                const ssize_t got = ::read(file.get(), buffer,
                                           sizeof(buffer));
                if (got < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    err = errno;
                    return -1;
                }
                if (got == 0) {
                    break;
                }
                old.append(buffer, static_cast<size_t>(got));
                if (old.size() > (1u << 20)) {
                    err = 0;
                    return 0;
                }
            }
            const bool ok =
                looksLikePriorBuildInfoSet(infoDir, name, old);
            err = 0;
            return ok ? 1 : 0;
        };
        int err = 0;
        bool refused = false;
        if (!claw::driver::fs_detail::publishStagingAt(
                staging.parentFd(), staging.name().c_str(), name.c_str(),
                staging.identity(), validate, err, refused)) {
            if (refused) {
                throw std::runtime_error(
                    "refusing to overwrite '" + (infoDir / name).string() +
                    "': it is an implicit build-info path and the "
                    "existing file is not a prior Claw build-info file. "
                    "The executable was built; move or remove that "
                    "file and build again.");
            }
            throw std::runtime_error(
                "Unable to publish build-info file '" +
                (infoDir / name).string() + "' (" + std::strerror(err) +
                ").");
        }
        staging.release();
    }
#else
    for (const auto& [name, content] : files) {
        guardAuxiliaryFile(infoDir / name);
        std::ofstream out(infoDir / name,
                          std::ios::binary | std::ios::trunc);
        out << content;
        out.close();
        if (!out) {
            throw std::runtime_error("Unable to write build-info file '" +
                                     (infoDir / name).string() + "'.");
        }
    }
#endif
}

} // namespace claw::driver
