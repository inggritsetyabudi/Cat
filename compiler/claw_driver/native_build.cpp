#include "claw_driver/native_build.h"

#include "claw_driver/driver_artifact.h"
#include "claw_driver/driver_fs.h"
#include "claw_driver/project_lock_name.h"

#include "claw_backend/codegen/llvm.h"
#include "claw_frontend/ast/ast.h"
#include "claw_ir/lir/lir.h"
#if defined(CLAW_ENABLE_LLVM_OBJECT)
#include "claw_backend/codegen/llvm_direct.h"
#include "claw_backend/linker/coff_linker.h"
#include "claw_backend/linker/elf_linker.h"
#include "claw_native/src/runtime_object.h"
#endif

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <algorithm>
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
#include <sys/file.h>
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

// Stage-4 object-cache index maintenance (integrasi64):
// prove up to kObjectCacheIndexMaxEntries object versions
// in objects/index.json, most recent first, and evict
// proven entry files nothing references any more. Runs
// only inside the project flock (populate / proven-hit
// touch during a structured build), so concurrent Claw
// builds of this project cannot interleave index or
// eviction; the publish and unlink steps are still
// identity-checked inside the pinned objects/ folder, so
// a non-Claw swap is refused or left alone, never
// followed. The index is advisory like the cache itself:
// every failure here is a silent bypass (a user-file or
// symlinked index is left byte-identical and simply not
// maintained or trusted), never a failed build. Recency
// is index order only -- mtimes are never read.
bool isObjectCacheEntryName(const std::string& name,
                            std::string& fingerprint) {
    constexpr std::string_view suffix = ".cat.o";
    if (name.size() != 64 + suffix.size() ||
        !name.ends_with(suffix)) {
        return false;
    }
    for (size_t i = 0; i < 64; ++i) {
        const char c = name[i];
        if (!((c >= '0' && c <= '9') ||
              (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    fingerprint = name.substr(0, 64);
    return true;
}

void maintainObjectCacheIndex(
    const Fd& objectsDir,
    const claw::driver::fingerprint_detail::ComputedFingerprint&
        computed,
    const std::string& currentHash) {
    using namespace claw::driver::fs_detail;
    namespace fp = claw::driver::fingerprint_detail;
    const std::string indexName =
        computed.objectCacheIndexPath.filename().string();
    // Judge the existing index inside the pinned folder:
    // absent, or exactly this regular prior-index file
    // (a truncated/corrupt one keeps the prefix and is
    // repaired from empty), may be replaced; anything
    // else -- user file, symlink, non-regular -- bypasses
    // index maintenance and eviction byte-identical.
    bool expectedPresent = false;
    FileIdentity expectedIdentity;
    std::string existingContent;
    std::vector<fp::ObjectCacheIndexEntry> oldEntries;
    {
        struct stat st {};
        int err = 0;
        if (statAtNoFollow(objectsDir.get(), indexName.c_str(),
                           st, err)) {
            if (!S_ISREG(st.st_mode)) {
                return;
            }
            Fd file = openFileAtNoFollow(objectsDir.get(),
                                         indexName.c_str(), err);
            struct stat fileStat {};
            if (!file ||
                ::fstat(file.get(), &fileStat) != 0 ||
                !S_ISREG(fileStat.st_mode) ||
                fileStat.st_dev != st.st_dev ||
                fileStat.st_ino != st.st_ino ||
                fileStat.st_size < 0 ||
                static_cast<std::uint64_t>(fileStat.st_size) >
                    (1u << 20)) {
                return;
            }
            std::array<char, 8192> buffer{};
            for (;;) {
                const ssize_t got =
                    ::read(file.get(), buffer.data(),
                           buffer.size());
                if (got < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return;
                }
                if (got == 0) {
                    break;
                }
                existingContent.append(
                    buffer.data(), static_cast<size_t>(got));
                if (existingContent.size() > (1u << 20)) {
                    return;
                }
            }
            if (!fp::looksLikePriorObjectCacheIndex(
                    existingContent)) {
                return; // user file: bypass intact
            }
            expectedPresent = true;
            expectedIdentity = identityOfStat(st);
            if (const auto parsed =
                    fp::parseObjectCacheIndex(existingContent);
                parsed.has_value()) {
                oldEntries = *parsed;
            }
        } else if (err != ENOENT) {
            return;
        }
    }
    std::vector<fp::ObjectCacheIndexEntry> entries;
    entries.push_back(fp::ObjectCacheIndexEntry{
        computed.objectFingerprint, currentHash});
    for (const fp::ObjectCacheIndexEntry& old : oldEntries) {
        if (old.objectFingerprint != computed.objectFingerprint &&
            entries.size() < fp::kObjectCacheIndexMaxEntries) {
            entries.push_back(old);
        }
    }
    const std::string rendered = fp::renderObjectCacheIndex(entries);
    if (!expectedPresent || rendered != existingContent) {
        UniqueStagingFile staging = UniqueStagingFile::create(
            objectsDir, computed.objectCacheIndexPath.parent_path(),
            indexName);
        int writeErr = 0;
        if (!writeAll(staging.fd(), rendered, writeErr) ||
            ::fchmod(staging.fd(), 0644) != 0) {
            return;
        }
        const auto validate =
            [&expectedPresent, &expectedIdentity](
                int parentFd, const char* entryName,
                FileIdentity& validated, int& err) -> int {
            struct stat st {};
            if (!statAtNoFollow(parentFd, entryName, st, err)) {
                err = 0;
                return 0; // vanished/appeared: refuse
            }
            if (!S_ISREG(st.st_mode) || !expectedPresent ||
                identityOfStat(st) != expectedIdentity) {
                err = 0;
                return 0;
            }
            Fd file =
                openFileAtNoFollow(parentFd, entryName, err);
            if (!file) {
                return err == ELOOP ? 0 : -1;
            }
            std::string head(64, '\0');
            const ssize_t got =
                ::read(file.get(), head.data(), head.size());
            if (got < 0) {
                err = errno;
                return -1;
            }
            head.resize(static_cast<size_t>(got));
            validated = identityOfStat(st);
            err = 0;
            return fp::looksLikePriorObjectCacheIndex(head) ? 1
                                                            : 0;
        };
        int err = 0;
        bool refused = false;
        if (!publishStagingAt(staging.parentFd(),
                              staging.name().c_str(),
                              indexName.c_str(),
                              staging.identity(), validate, err,
                              refused)) {
            return; // bypass: no index, no eviction
        }
        staging.release();
    }
    // Eviction: a proven prior-artifact entry file that
    // neither the new index nor any fingerprint record
    // references can never be reused again (nothing proves
    // its hash), so it is deleted identity-checked inside
    // the pinned folder. User files, symlinks, non-entry
    // names, and record-referenced entries are never
    // touched; a swap between judging and unlinking keeps
    // the swapped file (unlinkIfSameInodeAt), with the
    // adjacent check/unlink window the documented
    // residual, as in clean/publish.
    std::vector<std::string> protectedFingerprints;
    for (const fp::ObjectCacheIndexEntry& entry : entries) {
        protectedFingerprints.push_back(entry.objectFingerprint);
    }
    for (const std::string& referenced :
         fp::recordReferencedObjectFingerprints(computed)) {
        protectedFingerprints.push_back(referenced);
    }
    std::vector<std::string> names;
    {
        int err = 0;
        Fd dup = dupFd(objectsDir.get(), err);
        if (!dup) {
            return;
        }
        DIR* stream = ::fdopendir(dup.release());
        if (stream == nullptr) {
            return;
        }
        errno = 0;
        while (const dirent* entry = ::readdir(stream)) {
            const std::string name = entry->d_name;
            if (name != "." && name != "..") {
                names.push_back(name);
            }
        }
        const int readErr = errno;
        ::closedir(stream);
        if (readErr != 0) {
            return;
        }
    }
    for (const std::string& name : names) {
        std::string fingerprint;
        if (!isObjectCacheEntryName(name, fingerprint)) {
            continue;
        }
        bool isProtected = false;
        for (const std::string& kept : protectedFingerprints) {
            isProtected = isProtected || kept == fingerprint;
        }
        if (isProtected) {
            continue;
        }
        struct stat st {};
        int err = 0;
        if (!statAtNoFollow(objectsDir.get(), name.c_str(), st,
                            err) ||
            !S_ISREG(st.st_mode)) {
            continue; // symlink/non-regular: never deleted
        }
        Fd file =
            openFileAtNoFollow(objectsDir.get(), name.c_str(), err);
        struct stat fileStat {};
        if (!file || ::fstat(file.get(), &fileStat) != 0 ||
            fileStat.st_dev != st.st_dev ||
            fileStat.st_ino != st.st_ino ||
            !looksLikePriorArtifactFd(
                file.get(),
                static_cast<std::uint64_t>(fileStat.st_size),
                true)) {
            continue; // user file or swap: left intact
        }
        int ignored = 0;
        unlinkIfSameInodeAt(objectsDir.get(), name.c_str(),
                            file.get(), ignored);
    }
}

// Refresh index recency after a proven object-cache hit
// (and migrate a record-only proof into the index). The
// chain is opened, never created: a hit proved objects/
// existed, and if it vanished since, there is nothing to
// maintain. Advisory: failure never fails the build.
void touchObjectCacheIndex(
    const claw::driver::fingerprint_detail::ComputedFingerprint&
        computed,
    const std::filesystem::path& packageRoot,
    const std::string& currentHash) {
    using namespace claw::driver::fs_detail;
    try {
        if (currentHash.empty()) {
            return;
        }
        Fd current = pinDirectory(packageRoot);
        for (const char* component :
             {"target", "build", "objects"}) {
            int err = 0;
            Fd next = openDirAt(current.get(), component, err);
            if (!next) {
                return;
            }
            current = std::move(next);
        }
        maintainObjectCacheIndex(current, computed, currentHash);
    } catch (...) {
        return;
    }
}

// Stage-3 object-cache populate (integrasi63): copy the
// object this build just produced (held by fd) to
// target/build/objects/<object-fingerprint>.cat.o, creating
// the chain component by component inside the pinned
// package root so a symlinked component is bypassed, never
// followed. The cache is advisory, so every failure here
// is a silent bypass, never a failed build: a later build
// simply redoes codegen, and the fingerprint record's hash
// proof means a wrong or partial cache entry can never be
// trusted. An existing entry is replaced only when it is
// exactly the file judged here and a proven prior Claw
// relocatable object (a corrupt/tampered cache entry is
// repaired); a symlink, non-regular file, or user file at
// the cache path is left byte-identical and the cache is
// bypassed. An entry already holding the exact bytes is
// left untouched, mtime included. The objects/ folder is
// created only by a build that writes the entry into it.
// Stage 4: an exact or newly published entry also
// maintains the bounded multi-version index and eviction
// (maintainObjectCacheIndex); a bypassed entry maintains
// nothing, so the index never claims bytes that are not
// the proven entry.
void populateObjectCache(
    const claw::driver::fingerprint_detail::ComputedFingerprint&
        computed,
    const std::filesystem::path& packageRoot, int sourceFd,
    const std::string& sourceHash) {
    using namespace claw::driver::fs_detail;
    try {
        if (sourceHash.empty() || sourceFd < 0) {
            return;
        }
        Fd current = pinDirectory(packageRoot);
        std::filesystem::path display = packageRoot;
        for (const char* component : {"target", "build", "objects"}) {
            display /= component;
            int err = 0;
            Fd next = ensureDirAt(current.get(), component, err);
            if (!next) {
                return; // symlink/file component: bypass
            }
            current = std::move(next);
        }
        const std::string name =
            computed.objectCachePath.filename().string();
        Destination destination;
        destination.display = computed.objectCachePath;
        destination.publish = computed.objectCachePath;
        destination.role = "cached object artifact";
        destination.implicit = true;
        destination.relocatableObject = true;
        struct stat st {};
        int err = 0;
        if (statAtNoFollow(current.get(), name.c_str(), st, err)) {
            if (!S_ISREG(st.st_mode)) {
                return; // symlink/non-regular: bypass intact
            }
            Fd existing =
                openFileAtNoFollow(current.get(), name.c_str(), err);
            struct stat existingStat {};
            if (!existing ||
                ::fstat(existing.get(), &existingStat) != 0 ||
                existingStat.st_dev != st.st_dev ||
                existingStat.st_ino != st.st_ino ||
                !looksLikePriorArtifactFd(
                    existing.get(),
                    static_cast<std::uint64_t>(existingStat.st_size),
                    true)) {
                return; // user file or swap: bypass intact
            }
            const auto existingHash =
                claw::driver::fingerprint_detail::hashRegularFile(
                    computed.objectCachePath);
            if (existingHash.has_value() &&
                *existingHash == sourceHash) {
                // Already exact: entry untouched, index
                // recency/proof still maintained.
                maintainObjectCacheIndex(current, computed,
                                         sourceHash);
                return;
            }
            destination.expectedPresent = true;
            destination.expectedDevice =
                static_cast<unsigned long long>(st.st_dev);
            destination.expectedInode =
                static_cast<unsigned long long>(st.st_ino);
        } else if (err != ENOENT) {
            return;
        }
        UniqueStagingFile staging = UniqueStagingFile::create(
            current, computed.objectCachePath.parent_path(), name);
        if (::lseek(sourceFd, 0, SEEK_SET) < 0) {
            return;
        }
        std::array<char, 64 * 1024> buffer{};
        for (;;) {
            const ssize_t got =
                ::read(sourceFd, buffer.data(), buffer.size());
            if (got < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return;
            }
            if (got == 0) {
                break;
            }
            int writeErr = 0;
            if (!writeAll(staging.fd(),
                          std::string_view(
                              buffer.data(),
                              static_cast<size_t>(got)),
                          writeErr)) {
                return;
            }
        }
        publishArtifact(staging, destination, false, {});
        maintainObjectCacheIndex(current, computed, sourceHash);
    } catch (...) {
        // Advisory cache: populate failure never fails the
        // build that already produced its artifacts.
        return;
    }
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

// Stage-4 index maintenance, non-POSIX form: path-based
// and conservative like the populate below -- the index
// is created or replaced only when absent or a proven
// prior index, a user-file/symlinked index is bypassed
// byte-identical, and no eviction deletion happens here
// (the identity-checked unlink is POSIX-only; on this
// path `clean --cache` stays the bound). Windows has no
// native backend today and this form is not live-proven
// there. Advisory: every failure is a bypass.
void maintainObjectCacheIndex(
    const claw::driver::fingerprint_detail::ComputedFingerprint&
        computed,
    const std::string& currentHash) {
    namespace fp = claw::driver::fingerprint_detail;
    try {
        const auto objectsDir =
            computed.objectCacheIndexPath.parent_path();
        std::error_code error;
        const auto dirStatus =
            std::filesystem::symlink_status(objectsDir, error);
        if (error ||
            dirStatus.type() !=
                std::filesystem::file_type::directory) {
            return;
        }
        std::string existingContent;
        std::vector<fp::ObjectCacheIndexEntry> oldEntries;
        const auto status = std::filesystem::symlink_status(
            computed.objectCacheIndexPath, error);
        if (!error &&
            status.type() !=
                std::filesystem::file_type::not_found) {
            if (status.type() !=
                std::filesystem::file_type::regular) {
                return; // symlink/non-regular: bypass intact
            }
            std::ifstream in(computed.objectCacheIndexPath,
                             std::ios::binary);
            if (!in) {
                return;
            }
            existingContent.assign(
                (std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>());
            if (in.bad() ||
                existingContent.size() > (1u << 20) ||
                !fp::looksLikePriorObjectCacheIndex(
                    existingContent)) {
                return; // user file: bypass intact
            }
            if (const auto parsed =
                    fp::parseObjectCacheIndex(existingContent);
                parsed.has_value()) {
                oldEntries = *parsed;
            }
        }
        std::vector<fp::ObjectCacheIndexEntry> entries;
        entries.push_back(fp::ObjectCacheIndexEntry{
            computed.objectFingerprint, currentHash});
        for (const fp::ObjectCacheIndexEntry& old : oldEntries) {
            if (old.objectFingerprint !=
                    computed.objectFingerprint &&
                entries.size() <
                    fp::kObjectCacheIndexMaxEntries) {
                entries.push_back(old);
            }
        }
        const std::string rendered =
            fp::renderObjectCacheIndex(entries);
        if (rendered == existingContent) {
            return;
        }
        UniqueStagingFile staging = UniqueStagingFile::create(
            objectsDir,
            computed.objectCacheIndexPath.filename().string(),
            "");
        {
            std::ofstream out(staging.path(),
                              std::ios::binary | std::ios::trunc);
            out << rendered;
            out.close();
            if (!out) {
                return;
            }
        }
        publishStagingFile(staging.path(),
                           computed.objectCacheIndexPath, false);
        staging.release();
    } catch (...) {
        return;
    }
}

void touchObjectCacheIndex(
    const claw::driver::fingerprint_detail::ComputedFingerprint&
        computed,
    const std::filesystem::path& /*packageRoot*/,
    const std::string& currentHash) {
    if (!currentHash.empty()) {
        maintainObjectCacheIndex(computed, currentHash);
    }
}

// Stage-3 object-cache populate, non-POSIX form: path-based
// and conservative -- an existing entry is never replaced
// here (the prior-artifact fd proof is POSIX-only), so a
// corrupt entry on this path stays a permanent miss rather
// than a risk. Windows has no native backend today and
// this form is not live-proven there; the fd-pinned form
// above is the proven GNU/Linux one. Advisory like the
// POSIX form: every failure is a bypass, never a failed
// build, and objects/ is created only when filled.
void populateObjectCache(
    const claw::driver::fingerprint_detail::ComputedFingerprint&
        computed,
    const std::filesystem::path& packageRoot,
    const std::filesystem::path& sourcePath,
    const std::string& sourceHash) {
    try {
        if (sourceHash.empty()) {
            return;
        }
        const auto objectsDir =
            computed.objectCachePath.parent_path();
        for (const auto& dir :
             {packageRoot / "target", packageRoot / "target" / "build",
              objectsDir}) {
            std::error_code error;
            const auto status =
                std::filesystem::symlink_status(dir, error);
            if (!error &&
                status.type() !=
                    std::filesystem::file_type::not_found &&
                status.type() !=
                    std::filesystem::file_type::directory) {
                return; // symlink/file component: bypass
            }
        }
        std::error_code error;
        const auto existing = std::filesystem::symlink_status(
            computed.objectCachePath, error);
        if (!error &&
            existing.type() !=
                std::filesystem::file_type::not_found) {
            // Never replace an existing entry here; an
            // entry already holding the exact bytes still
            // maintains the stage-4 index proof.
            const auto existingHash =
                claw::driver::fingerprint_detail::hashRegularFile(
                    computed.objectCachePath);
            if (existingHash.has_value() &&
                *existingHash == sourceHash) {
                maintainObjectCacheIndex(computed, sourceHash);
            }
            return;
        }
        std::filesystem::create_directories(objectsDir, error);
        if (error) {
            return;
        }
        std::ifstream in(sourcePath, std::ios::binary);
        if (!in) {
            return;
        }
        const std::string bytes(
            (std::istreambuf_iterator<char>(in)),
            std::istreambuf_iterator<char>());
        if (in.bad() ||
            claw::driver::fingerprint_detail::sha256Hex(bytes) !=
                sourceHash) {
            return;
        }
        UniqueStagingFile staging = UniqueStagingFile::create(
            objectsDir,
            computed.objectCachePath.filename().string(), "");
        {
            std::ofstream out(staging.path(),
                              std::ios::binary | std::ios::trunc);
            out << bytes;
            out.close();
            if (!out) {
                return;
            }
        }
        publishStagingFile(staging.path(),
                           computed.objectCachePath, false);
        staging.release();
        maintainObjectCacheIndex(computed, sourceHash);
    } catch (...) {
        return;
    }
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

ProjectBuildLock::~ProjectBuildLock() { release(); }

ProjectBuildLock& ProjectBuildLock::operator=(
    ProjectBuildLock&& other) noexcept {
    if (this != &other) {
        release();
        fd_ = other.fd_;
        handle_ = other.handle_;
        other.fd_ = -1;
        other.handle_ = nullptr;
    }
    return *this;
}

void ProjectBuildLock::release() noexcept {
    if (fd_ >= 0) {
#if defined(CLAW_DRIVER_FS_POSIX)
        // Closing the fd would release the flock too; the
        // explicit unlock keeps the intent readable.
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
#endif
        fd_ = -1;
    }
    if (handle_ != nullptr) {
#if defined(_WIN32)
        ::ReleaseMutex(static_cast<HANDLE>(handle_));
        ::CloseHandle(static_cast<HANDLE>(handle_));
#endif
        handle_ = nullptr;
    }
}

ProjectBuildLock acquireProjectBuildLock(
    const claw::workspace::LoadedProject& project,
    const std::function<void()>& onWait) {
#if defined(CLAW_DRIVER_FS_POSIX)
    if (!project.structuredPackage) {
        return ProjectBuildLock{};
    }
    // Pinning canonicalizes first, so two spellings of the
    // same project folder (a symlinked path and the real
    // one) lock the same directory inode.
    Fd root = pinDirectory(project.packageRoot);
    if (::flock(root.get(), LOCK_EX | LOCK_NB) != 0) {
        if (errno == EWOULDBLOCK) {
            if (onWait) {
                onWait();
            }
            while (::flock(root.get(), LOCK_EX) != 0) {
                if (errno != EINTR) {
                    throw std::runtime_error(
                        "Unable to lock the project folder '" +
                        project.packageRoot.string() + "' (" +
                        std::strerror(errno) + ").");
                }
            }
        } else if (errno == ENOLCK || errno == EOPNOTSUPP) {
            // A filesystem without flock (some network
            // mounts): build unlocked rather than refuse a
            // build that worked before the lock existed.
            // Concurrent builds there keep the named publish
            // refusal; every sentinel guarantee is unchanged.
            return ProjectBuildLock{};
        } else {
            throw std::runtime_error(
                "Unable to lock the project folder '" +
                project.packageRoot.string() + "' (" +
                std::strerror(errno) + ").");
        }
    }
    return ProjectBuildLock(root.release());
#elif defined(_WIN32)
    if (!project.structuredPackage) {
        return ProjectBuildLock{};
    }
    // Named-mutex form of the same lock (project_lock_name.h):
    // canonicalize first so two spellings of one project folder
    // name the same mutex. Not live-proven: no Windows runner
    // has exercised this yet (platform-expansion.md gate 5).
    std::error_code error;
    const auto canonical =
        std::filesystem::canonical(project.packageRoot, error);
    if (error) {
        throw std::runtime_error(
            "Unable to open project folder '" +
            project.packageRoot.string() + "' (" + error.message() +
            ").");
    }
    const std::wstring name =
        lock_detail::projectLockMutexName(canonical.wstring());
    HANDLE mutex = ::CreateMutexW(nullptr, FALSE, name.c_str());
    if (mutex == nullptr) {
        throw std::runtime_error(
            "Unable to lock the project folder '" +
            project.packageRoot.string() + "' (Windows error " +
            std::to_string(::GetLastError()) + ").");
    }
    DWORD wait = ::WaitForSingleObject(mutex, 0);
    if (wait == WAIT_TIMEOUT) {
        if (onWait) {
            onWait();
        }
        wait = ::WaitForSingleObject(mutex, INFINITE);
    }
    // WAIT_ABANDONED means the previous holder died holding the
    // lock; ownership passes to us, exactly as flock release on
    // holder death does on POSIX.
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        const DWORD code = ::GetLastError();
        ::CloseHandle(mutex);
        throw std::runtime_error(
            "Unable to lock the project folder '" +
            project.packageRoot.string() + "' (Windows error " +
            std::to_string(code) + ").");
    }
    return ProjectBuildLock(static_cast<void*>(mutex));
#else
    (void)project;
    (void)onWait;
    return ProjectBuildLock{};
#endif
}

NativeBuildResult buildNativeExecutable(
    const claw::workspace::LoadedProject& project,
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units,
    const std::filesystem::path& outputPath,
    bool explicitOutput,
    claw::driver::NativeBuildProfile profile,
    const std::function<void(claw::driver::NativeBuildStage)>& onStage) {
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
#if defined(_WIN32)
    // std.fs/std.io are still POSIX-shaped (Linux open flags,
    // struct stat layout, getdents64; see stdlib/std/fs.cat).
    // On Windows they are refused by name at build time
    // instead of failing as undefined symbols at link or,
    // worse, running with wrong flag values. The Windows
    // stdlib slice (FindFirstFileW listing, _stat64, UCRT
    // flags) is staged separately; check/fmt/doc of such a
    // program still work, only native build/run refuse.
    for (const auto& unit : project.units) {
        if (unit.logicalPath == "std/fs.cat" ||
            unit.logicalPath == "std/io.cat") {
            throw std::runtime_error(
                "std.fs/std.io are not yet supported on Windows "
                "x86_64: their foreign surface is POSIX-shaped "
                "(Linux flags, struct stat, getdents64) and the "
                "Windows stdlib slice is staged. Programs using "
                "only std.string/std.path/std.process and the "
                "core language build and run on Windows today; "
                "no fallback was attempted.");
        }
    }
#endif
    // The one backend uses the runtime object Claw emits from IR;
    // no runtime C source is located or compiled at user build time.
    // A build writes the executable and its implicit <output>.cat.o
    // object only -- no .ll file, and no verified-IR string is
    // materialized. IR is on demand: `claw llvm [--release] [input]`.
    const auto absoluteOutput = std::filesystem::absolute(outputPath);
    auto nativeInputPath = absoluteOutput;
    nativeInputPath += ".cat.o";
    const auto outputDir = absoluteOutput.parent_path();
    const bool releaseProfile =
        profile == claw::driver::NativeBuildProfile::Release;
    // Fingerprint/cache (integrasi62): structured projects
    // only. Computing it reads inputs only and creates
    // nothing, so a rejection later still leaves no trace.
    // A proven hit (fingerprint matches the record and the
    // executable + .cat.o hashes match it) skips lowering,
    // admission, backend and link entirely -- the frontend
    // already ran in the driver, so warnings and diagnostics
    // are exactly a full build's -- and the binary is not
    // rewritten. Any doubt is a miss and the full build
    // below runs with its existing guards unchanged.
    const auto computedFingerprint =
        claw::driver::fingerprint_detail::computeFingerprint(
            project, releaseProfile, absoluteOutput, entryModule);
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    if (computedFingerprint.has_value() &&
        claw::driver::fingerprint_detail::isCacheHit(
            *computedFingerprint, explicitOutput)) {
        // The hit still passes every implicit-path guard a
        // rebuild would (a build-info user file planted
        // after the recorded build refuses here, exactly as
        // it would at auxiliary publish), it just writes no
        // artifact.
        std::vector<ProtectedPath> protectedPaths;
        for (const auto& unit : project.units) {
            protectedPaths.push_back({unit.path, "the input source"});
        }
        if (!project.inputPath.empty()) {
            protectedPaths.push_back(
                {project.inputPath, "the build input"});
        }
        if (project.configPath.has_value()) {
            protectedPaths.push_back(
                {*project.configPath, "the project manifest"});
        }
        const Destination outputDestination =
            resolveOutputDestination(absoluteOutput, explicitOutput,
                                     protectedPaths);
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
                "' resolves to the same file as its implicit "
                "object artifact '" +
                nativeInputPath.string() +
                "'; refusing to overwrite it. Choose a "
                "different output path.");
        }
        guardImplicitOutputParent(project, explicitOutput,
                                  releaseProfile);
        const auto auxiliaryGuard =
            guardStructuredAuxiliary(project, outputDir,
                                     releaseProfile);
        // Stage 3: a no-op hit also populates the object
        // cache from the proven `.cat.o` when the entry is
        // absent (first build after the cache landed, or
        // objects/ deleted by hand), so a later link-only
        // change can reuse it. An entry that is present in
        // any form is left alone here -- a corrupt one is
        // repaired by the full codegen its proof failure
        // forces later -- which keeps the hit path at one
        // stat. Advisory: populate failure bypasses
        // silently and the hit still writes no artifact.
        {
            std::error_code cacheStatusError;
            const auto cacheStatus =
                std::filesystem::symlink_status(
                    computedFingerprint->objectCachePath,
                    cacheStatusError);
            if (!cacheStatusError &&
                cacheStatus.type() !=
                    std::filesystem::file_type::not_found) {
                // Present: nothing to populate.
            } else
#if defined(CLAW_DRIVER_FS_POSIX)
            {
            const auto objectHash =
                claw::driver::fingerprint_detail::hashRegularFile(
                    nativeInputPath);
            const int objectFd = ::open(
                nativeInputPath.c_str(),
                O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            if (objectHash.has_value() && objectFd >= 0) {
                populateObjectCache(*computedFingerprint,
                                    project.packageRoot, objectFd,
                                    *objectHash);
            }
            if (objectFd >= 0) {
                ::close(objectFd);
            }
            }
#else
            {
            const auto objectHash =
                claw::driver::fingerprint_detail::hashRegularFile(
                    nativeInputPath);
            if (objectHash.has_value()) {
                populateObjectCache(*computedFingerprint,
                                    project.packageRoot,
                                    nativeInputPath, *objectHash);
            }
            }
#endif
        }
        if (onStage) {
            onStage(claw::driver::NativeBuildStage::Lowering);
            onStage(claw::driver::NativeBuildStage::Emitting);
            onStage(claw::driver::NativeBuildStage::Linking);
        }
        return NativeBuildResult{absoluteOutput,
                                 auxiliaryGuard.buildInfo,
                                 auxiliaryGuard.fingerprint,
                                 computedFingerprint, true, false};
    }
#endif
    // Stage 3 object cache: when the full fingerprint
    // missed but the prior record proves the cached
    // whole-program object current for exactly this build's
    // codegen inputs (only a link-input/output-name change,
    // a deleted/tampered executable, or a default clean
    // separates this build from the recorded one), reuse
    // those proven bytes and run only the link below:
    // lowering, admission, and backend emission are
    // skipped, while every artifact guard, the `.cat.o`
    // publish, the link, and the auxiliary publish run
    // exactly as a full build's. Any doubt -- changed
    // source, corrupt/tampered/symlinked/unproven cache
    // entry -- is a miss and codegen runs in full, after
    // which the cache entry is repaired or bypassed.
    std::optional<std::string> cachedObject;
#if defined(CLAW_ENABLE_LLVM_OBJECT)
    if (computedFingerprint.has_value()) {
        cachedObject = claw::driver::fingerprint_detail::
            provenCachedObject(*computedFingerprint);
    }
#endif
    const bool objectCacheHit = cachedObject.has_value();
    if (onStage) {
        onStage(claw::driver::NativeBuildStage::Lowering);
    }
    std::optional<claw::frontend::LirProgram> lir;
    if (!objectCacheHit) {
        lir = claw::frontend::buildLirProgram(entryModule, units);
    }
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
        if (!objectCacheHit) {
            try {
                claw::codegen::admitDirectNativeProgram(
                    *lir, moduleSourcePaths(project));
            } catch (const std::exception& error) {
                rethrowWithBoundary(error);
            }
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
        const auto auxiliaryGuard =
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
        if (objectCacheHit) {
            // Write the proven cached bytes into the held
            // staging fd, exactly as emission would: the
            // publish, identity hold, and link below are
            // unchanged, so the `.cat.o` beside the
            // executable is byte-identical to the cached
            // object and LLD reads it through the held fd.
            int writeErr = 0;
            if (!claw::driver::fs_detail::writeAll(
                    objectStaging.fd(), *cachedObject, writeErr)) {
                throw std::runtime_error(
                    "Unable to stage the cached object artifact '" +
                    nativeInputPath.string() + "' (" +
                    std::strerror(writeErr) + ").");
            }
        } else {
            try {
                // Emit into the held staging fd, never by
                // path: a staging name swapped during
                // emission cannot redirect the object write
                // or be replaced by it.
                claw::codegen::emitDirectNativeObjectFd(
                    *lir, objectStaging.fd(), release,
                    moduleSourcePaths(project));
            } catch (const std::exception& error) {
                rethrowWithBoundary(error);
            }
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
        if (!objectCacheHit && computedFingerprint.has_value()) {
            // Populate/repair the object cache from the
            // object just emitted (read through the held,
            // identity-verified fd above; the staging fd is
            // write-only), before the link: the object is
            // valid codegen output even if the link then
            // fails, and the record written after a
            // successful build is what proves it. A failed
            // link writes no record, so an unproven entry
            // is simply never trusted. Advisory: populate
            // failure never fails this build.
            const auto objectHash =
                claw::driver::fingerprint_detail::hashRegularFile(
                    nativeInputPath);
            if (objectHash.has_value()) {
                populateObjectCache(*computedFingerprint,
                                    project.packageRoot,
                                    catObjectFd.get(), *objectHash);
            }
        }
#else
        ensureDirectory(outputDir);
        ensureDirectory(outputDestination.publish.parent_path());
        if (objectCacheHit) {
            std::ofstream out(nativeInputPath,
                              std::ios::binary | std::ios::trunc);
            out << *cachedObject;
            out.close();
            if (!out) {
                throw std::runtime_error(
                    "Unable to write the cached object artifact '" +
                    nativeInputPath.string() + "'.");
            }
        } else {
            try {
                claw::codegen::emitDirectNativeObject(
                    *lir, nativeInputPath, release,
                    moduleSourcePaths(project));
            } catch (const std::exception& error) {
                rethrowWithBoundary(error);
            }
            if (computedFingerprint.has_value()) {
                const auto objectHash =
                    claw::driver::fingerprint_detail::
                        hashRegularFile(nativeInputPath);
                if (objectHash.has_value()) {
                    populateObjectCache(*computedFingerprint,
                                        project.packageRoot,
                                        nativeInputPath,
                                        *objectHash);
                }
            }
        }
#endif
        if (onStage) {
            onStage(claw::driver::NativeBuildStage::Linking);
        }
        // The progress line stays open across the link: closing
        // it here froze the counter one step short of full with
        // Completed below it. Nothing prints over the open line
        // during the link -- LLD output is captured into strings
        // and reported through the exception path, where the
        // driver closes the line before printing the failure.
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
                    ? (project.linkLibraries.empty() ? project.config->linkLibraries : project.linkLibraries)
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
#if defined(_WIN32)
            claw::native::link::linkCoffExecutable(
#else
            claw::native::link::linkElfExecutable(
#endif
                nativeInputPath,
                runtimeStaging.has_value()
                    ? std::optional<std::filesystem::path>(
                          runtimeStaging->path())
                    : std::nullopt,
                stagingOutput.path(), release,
                project.config.has_value()
                    ? (project.linkLibraries.empty() ? project.config->linkLibraries : project.linkLibraries)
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
        if (objectCacheHit && computedFingerprint.has_value() &&
            cachedObject.has_value()) {
            // Stage 4: refresh index recency for the proven
            // hit (migrating a record-only proof into the
            // index) and evict past the cap, inside the
            // project flock. Advisory: never fails the
            // build that just linked.
            touchObjectCacheIndex(
                *computedFingerprint, project.packageRoot,
                claw::driver::fingerprint_detail::sha256Hex(
                    *cachedObject));
        }
        return NativeBuildResult{absoluteOutput,
                                 auxiliaryGuard.buildInfo,
                                 auxiliaryGuard.fingerprint,
                                 computedFingerprint, false,
                                 objectCacheHit};
    }
#endif
    (void)absoluteOutput;
    (void)nativeInputPath;
    throw std::runtime_error(
        "native backend 'llvm-direct-lld' is unavailable in this "
        "frontend-only build; no fallback was attempted.");
}

// Structured-build auxiliary output (build-info/ beside the
// executable, the fingerprint record under
// target/build/fingerprints/): only directories this build
// fills are created -- no display folders (integrasi62).
// Implicit paths the user never named, guarded before the
// build in buildNativeExecutable and re-judged here at
// write time. Folders are created only when absent and
// never followed through a symlink; build-info and the
// fingerprint record are published from O_EXCL staging
// inside their pinned folders with the same
// validate-and-exchange publish as artifacts, so a user
// file or symlink swapped in after preflight is refused
// with its sentinel byte-identical instead of truncated.
// A file whose bytes would not change (the cache-hit case)
// is not republished at all.
void writeStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& builtPath, NativeBuildProfile profile,
    const std::string& projectName,
    const NativeBuildResult& buildResult) {
    if (!project.structuredPackage) {
        return;
    }
    const auto& buildInfoIdentities = buildResult.buildInfoIdentities;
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
    Fd fingerprintDirFd;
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
        infoDirFd = ensureUnder(outputParentFd, "build-info",
                                outputParent / "build-info");
        // The fingerprint chain is created only when this
        // build will write a record into it; a build with
        // no computed fingerprint creates no empty folder.
        if (buildResult.fingerprint.has_value()) {
            Fd rootFd = pinDirectory(project.packageRoot);
            Fd current;
            {
                int err = 0;
                current = claw::driver::fs_detail::dupFd(
                    rootFd.get(), err);
                if (!current) {
                    throw std::runtime_error(
                        "Unable to pin project folder '" +
                        project.packageRoot.string() + "'.");
                }
            }
            std::filesystem::path display = project.packageRoot;
            for (const char* component :
                 {"target", "build", "fingerprints"}) {
                display /= component;
                current = ensureUnder(current, component, display);
            }
            fingerprintDirFd = std::move(current);
        }
    }
#else
    (void)buildInfoIdentities;
    for (const auto& dir :
         auxiliaryDirectories(project, outputParent, release)) {
        guardAuxiliaryDirectory(dir);
        if (!buildResult.fingerprint.has_value() &&
            dir.filename() != "build-info") {
            continue; // no record this build: no empty folders
        }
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
        // Sorted by name: the prior-artifact proof
        // (looksLikePriorDependencyInfo) requires sorted,
        // non-empty version tokens, so every dependency form
        // writes one -- a git pin has no version in the
        // manifest and must not write an empty token, or the
        // next build would refuse its own build-info.
        std::vector<std::pair<std::string, std::string>> deps;
        for (const auto& [name, spec] : project.config->dependencies) {
            std::string token;
            if (!spec.path.empty()) {
                token = "path:" + spec.path;
            } else if (!spec.git.empty()) {
                token = "git:" + spec.git + "#" +
                        (spec.tag.empty() ? spec.rev
                                          : "tag:" + spec.tag);
            } else {
                token = spec.version;
            }
            deps.emplace_back(name, std::move(token));
        }
        std::sort(deps.begin(), deps.end());
        for (const auto& [name, token] : deps) {
            dependencyInfo += name + " " + token + "\n";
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
    // True when `name` inside the pinned folder is exactly
    // the judged file and already holds `content`: publish
    // would change nothing (the cache-hit case), so the
    // file is left untouched, mtime included.
    const auto alreadyCurrent =
        [](const Fd& dirFd, const std::string& name,
           const BuildInfoIdentity& expected,
           const std::string& content) {
            using namespace claw::driver::fs_detail;
            if (!expected.present) {
                return false;
            }
            int err = 0;
            Fd file = openFileAtNoFollow(dirFd.get(), name.c_str(),
                                         err);
            if (!file) {
                return false;
            }
            struct stat st {};
            if (::fstat(file.get(), &st) != 0 ||
                !S_ISREG(st.st_mode) ||
                static_cast<unsigned long long>(st.st_dev) !=
                    expected.device ||
                static_cast<unsigned long long>(st.st_ino) !=
                    expected.inode ||
                st.st_size < 0 ||
                static_cast<std::uint64_t>(st.st_size) !=
                    content.size()) {
                return false;
            }
            std::string old;
            old.reserve(content.size());
            char buffer[4096];
            for (;;) {
                const ssize_t got =
                    ::read(file.get(), buffer, sizeof(buffer));
                if (got < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return false;
                }
                if (got == 0) {
                    break;
                }
                old.append(buffer, static_cast<size_t>(got));
                if (old.size() > content.size()) {
                    return false;
                }
            }
            return old == content;
        };
    for (const auto& [name, content] : files) {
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
        if (alreadyCurrent(infoDirFd, name, expected, content)) {
            continue;
        }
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
    // The fingerprint record, published last: it certifies
    // the executable + object hashes of this finished
    // build, so it must never describe artifacts a later
    // step could still replace. Same staging + validate-
    // and-exchange publish as build-info; the validator
    // requires exactly the record file judged before the
    // build (or its judged absence) and the prior-record
    // proof, so a swapped-in user file or symlink is
    // refused intact. Identical bytes are not republished.
    if (buildResult.fingerprint.has_value()) {
        const auto& computed = *buildResult.fingerprint;
        const std::string recordName =
            computed.recordPath.filename().string();
        const std::string recordContent =
            claw::driver::fingerprint_detail::
                renderFingerprintRecord(computed);
        const BuildInfoIdentity& expected =
            buildResult.fingerprintIdentity;
        if (!alreadyCurrent(fingerprintDirFd, recordName, expected,
                            recordContent)) {
            UniqueStagingFile staging = UniqueStagingFile::create(
                fingerprintDirFd, computed.recordPath.parent_path(),
                recordName);
            {
                int err = 0;
                if (!claw::driver::fs_detail::writeAll(
                        staging.fd(), recordContent, err)) {
                    throw std::runtime_error(
                        "Unable to write build fingerprint record '" +
                        computed.recordPath.string() + "'.");
                }
            }
            const auto validate =
                [&expected](
                    int parentFd, const char* entryName,
                    claw::driver::fs_detail::FileIdentity& validated,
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
                if (!S_ISREG(st.st_mode) || !expected.present ||
                    static_cast<unsigned long long>(st.st_dev) !=
                        expected.device ||
                    static_cast<unsigned long long>(st.st_ino) !=
                        expected.inode) {
                    err = 0;
                    return 0;
                }
                validated = identityOfStat(st);
                Fd file = openFileAtNoFollow(parentFd, entryName, err);
                if (!file) {
                    return err == ELOOP ? 0 : -1;
                }
                std::string head(64, '\0');
                const ssize_t got =
                    ::read(file.get(), head.data(), head.size());
                if (got < 0) {
                    err = errno;
                    return -1;
                }
                head.resize(static_cast<size_t>(got));
                err = 0;
                return claw::driver::fingerprint_detail::
                           looksLikePriorFingerprintRecord(head)
                           ? 1
                           : 0;
            };
            int err = 0;
            bool refused = false;
            if (!claw::driver::fs_detail::publishStagingAt(
                    staging.parentFd(), staging.name().c_str(),
                    recordName.c_str(), staging.identity(), validate,
                    err, refused)) {
                if (refused) {
                    throw std::runtime_error(
                        "refusing to overwrite '" +
                        computed.recordPath.string() +
                        "': it is an implicit build fingerprint "
                        "path and the existing file is not a prior "
                        "Claw fingerprint record. The executable "
                        "was built; move or remove that file and "
                        "build again.");
                }
                throw std::runtime_error(
                    "Unable to publish build fingerprint record '" +
                    computed.recordPath.string() + "' (" +
                    std::strerror(err) + ").");
            }
            staging.release();
        }
    }
#else
    for (const auto& [name, content] : files) {
        artifact_detail::guardAuxiliaryFile(infoDir / name);
        std::ofstream out(infoDir / name,
                          std::ios::binary | std::ios::trunc);
        out << content;
        out.close();
        if (!out) {
            throw std::runtime_error("Unable to write build-info file '" +
                                     (infoDir / name).string() + "'.");
        }
    }
    // Non-POSIX fingerprint publish: path-based staging +
    // rename with the same prior-record proof judged first.
    // Windows has no native backend today; this form is not
    // live-proven there (same boundary as build-info above).
    if (buildResult.fingerprint.has_value()) {
        const auto& computed = *buildResult.fingerprint;
        const std::string recordContent =
            claw::driver::fingerprint_detail::
                renderFingerprintRecord(computed);
        std::error_code statusError;
        const auto status = std::filesystem::symlink_status(
            computed.recordPath, statusError);
        bool identical = false;
        if (!statusError &&
            status.type() != std::filesystem::file_type::not_found) {
            std::string head;
            if (status.type() ==
                std::filesystem::file_type::regular) {
                std::ifstream in(computed.recordPath,
                                 std::ios::binary);
                head.assign((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
                identical = head == recordContent;
            }
            if (!identical &&
                !claw::driver::fingerprint_detail::
                     looksLikePriorFingerprintRecord(head)) {
                throw std::runtime_error(
                    "refusing to overwrite '" +
                    computed.recordPath.string() +
                    "': it is an implicit build fingerprint path "
                    "and the existing file is not a prior Claw "
                    "fingerprint record. The executable was "
                    "built; move or remove that file and build "
                    "again.");
            }
        }
        if (!identical) {
            UniqueStagingFile staging = UniqueStagingFile::create(
                computed.recordPath.parent_path(),
                computed.recordPath.filename().string(), "");
            {
                std::ofstream out(staging.path(),
                                  std::ios::binary | std::ios::trunc);
                out << recordContent;
                out.close();
                if (!out) {
                    throw std::runtime_error(
                        "Unable to write build fingerprint record '" +
                        computed.recordPath.string() + "'.");
                }
            }
            publishStagingFile(staging.path(), computed.recordPath,
                               false);
            staging.release();
        }
    }
#endif
}

} // namespace claw::driver
